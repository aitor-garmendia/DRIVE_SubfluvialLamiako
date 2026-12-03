// ATrafficCar -- Perfil de fisica realista (ver Objects/TrafficPhysicsTuning.h).
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Audio/TrafficEngineSynth.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "ChaosVehicleWheel.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TrafficVehicleLightsComponent.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "Engine/SkeletalMesh.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficPhysics, Log, All);

static TAutoConsoleVariable<float> CVarTrafficLightUpshiftMaxRpm(
	TEXT("traffic.Gearbox.LightUpshiftMaxRpm"),
	2500.f,
	TEXT("Rpm maximas a las que la IA sube de marcha conduciendo con poco pie (se usa la menor de esta y UpshiftLightRpmFraction x MaxRPM)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficPhysicsTuning(
	TEXT("traffic.Physics.Tuning"),
	1,
	TEXT("1 = aplicar el perfil de fisica realista (FTrafficPhysicsTuning) a los coches que se crean; 0 = valores del Blueprint."),
	ECVF_Default);

void ATrafficCar::ApplyPhysicsTuning(bool bForce)
{
	if ((bPhysicsTuningApplied && !bForce) || !PhysicsTuning.bEnabled || CVarTrafficPhysicsTuning.GetValueOnGameThread() == 0)
	{
		return;
	}
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	USkeletalMeshComponent* SkMesh = GetMesh();
	if (!Move || !SkMesh || !GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;
	}
	bPhysicsTuningApplied = true;
	const FTrafficPhysicsTuning& T = PhysicsTuning;

	// 1) Caja: sin punto muerto. Chaos copia la transmision al crear el vehiculo, asi que hay que recrearlo
	//    (antes de los ajustes por rueda, que se pierden al recrear).
	if (T.bInstantGearChange && Move->TransmissionSetup.GearChangeTime > 0.f)
	{
		Move->TransmissionSetup.GearChangeTime = 0.f;
		Move->RecreatePhysicsState();
	}

	// 1') Barra estabilizadora: Chaos la copia de la rueda al crear el vehiculo -> en la clase de rueda y recrear.
	if (T.RollbarScaling >= 0.f)
	{
		bool bChanged = false;
		for (int32 i = 0; i < Move->WheelSetups.Num(); ++i)
		{
			if (UChaosVehicleWheel* WheelCDO = Move->WheelSetups[i].WheelClass ? Move->WheelSetups[i].WheelClass.GetDefaultObject() : nullptr)
			{
				if (!FMath::IsNearlyEqual(WheelCDO->RollbarScaling, T.RollbarScaling))
				{
					WheelCDO->RollbarScaling = T.RollbarScaling;
					bChanged = true;
				}
			}
		}
		// Las ruedas de este coche ya existen (Chaos las crea una vez a partir de la clase): tambien en ellas.
		for (UChaosVehicleWheel* W : Move->Wheels)
		{
			if (W && !FMath::IsNearlyEqual(W->RollbarScaling, T.RollbarScaling))
			{
				W->RollbarScaling = T.RollbarScaling;
				bChanged = true;
			}
		}
		if (bChanged)
		{
			Move->RecreatePhysicsState();
		}
		// Diagnostico: Chaos agrupa los ejes por clase de rueda y la barra solo actua en ejes de exactamente 2 ruedas.
		TMap<UClass*, int32> PerClass;
		for (const FChaosWheelSetup& WS : Move->WheelSetups)
		{
			PerClass.FindOrAdd(WS.WheelClass.Get())++;
		}
		FString Cls;
		for (const TPair<UClass*, int32>& KV : PerClass)
		{
			Cls += FString::Printf(TEXT("%s x%d; "), KV.Key ? *KV.Key->GetName() : TEXT("?"), KV.Value);
		}
		static int32 LoggedRollbar = 0;
		if (LoggedRollbar++ < 12)
		{
			UE_LOG(LogTemp, Display, TEXT("TRAFFIC_ROLLBAR %s: barra %.2f (rueda 0: %.2f) | clases de rueda: %s"), *GetClass()->GetName(),
				T.RollbarScaling, Move->Wheels.Num() > 0 && Move->Wheels[0] ? Move->Wheels[0]->RollbarScaling : -1.f, *Cls);
		}
	}

	// 1a) Ritmo de los pedales (lo aplica el componente al pasar las entradas a la fisica; tambien el modelo cinematico).
	if (T.BrakeRiseRate > 0.f) { Move->BrakeInputRate.RiseRate = T.BrakeRiseRate; }
	if (T.BrakeFallRate > 0.f) { Move->BrakeInputRate.FallRate = T.BrakeFallRate; }
	if (T.ThrottleFallRate > 0.f) { Move->ThrottleInputRate.FallRate = T.ThrottleFallRate; }

	// 1b) Cambio de marchas: lo decide la IA (UpdateAIGearbox) en lugar de la automatica de Chaos.
	bAIGearboxActive = T.bAIShiftSchedule && Move->TransmissionSetup.ForwardGearRatios.Num() >= 2;
	Move->SetUseAutomaticGears(!bAIGearboxActive);

	// 2) Geometria de las ruedas en espacio de componente: eje delantero y plano de apoyo.
	const int32 NW = FMath::Min(Move->WheelSetups.Num(), Move->Wheels.Num());
	TArray<float> WheelX;
	WheelX.SetNum(NW);
	float SumX = 0.f;
	float WheelBottom = TNumericLimits<float>::Max();
	int32 BonesFound = 0;
	for (int32 i = 0; i < NW; ++i)
	{
		const FName Bone = Move->WheelSetups[i].BoneName;
		WheelX[i] = 0.f;
		if (SkMesh->GetBoneIndex(Bone) != INDEX_NONE)
		{
			const FVector P = SkMesh->GetBoneLocation(Bone, EBoneSpaces::ComponentSpace);
			WheelX[i] = P.X;
			if (Move->Wheels[i])
			{
				WheelBottom = FMath::Min(WheelBottom, (float)P.Z - Move->Wheels[i]->WheelRadius);
			}
			++BonesFound;
		}
		SumX += WheelX[i];
	}
	const float MeanX = NW > 0 ? SumX / NW : 0.f;

	// 2b) Carga para el agarre = carga estatica (ver bStaticWheelLoadForGrip). La suspension de Chaos apunta a la
	//     configuracion del objeto por defecto de la clase de rueda; se cambia solo esa copia de fisica (no la
	//     propiedad, para no ensuciar el asset en el editor). Cada coche nuevo la vuelve a rellenar desde la
	//     propiedad al crearse, por eso se reaplica aqui siempre.
	if (T.bStaticWheelLoadForGrip)
	{
		for (int32 i = 0; i < Move->WheelSetups.Num(); ++i)
		{
			if (UChaosVehicleWheel* WheelCDO = Move->WheelSetups[i].WheelClass ? Move->WheelSetups[i].WheelClass.GetDefaultObject() : nullptr)
			{
				const_cast<Chaos::FSimpleSuspensionConfig&>(WheelCDO->GetPhysicsSuspensionConfig()).WheelLoadRatio = 0.f;
			}
		}
	}

	// 3) Agarre por eje (respecto al material por defecto), ABS/TC y frenos.
	TuningWheelIsFront.SetNum(NW);
	for (int32 i = 0; i < NW; ++i)
	{
		const bool bFront = BonesFound == NW ? WheelX[i] > MeanX : (Move->Wheels[i] && Move->Wheels[i]->bAffectedBySteering);
		TuningWheelIsFront[i] = bFront ? 1 : 0;
	}
	bBrakingGripActive = false;
	ApplyTireFriction(false);
	for (int32 i = 0; i < NW; ++i)
	{
		const bool bFront = TuningWheelIsFront[i] != 0;
		Move->SetABSEnabled(i, T.bABS);
		Move->SetTractionControlEnabled(i, T.bTractionControl);
		const float Brake = bFront ? T.FrontBrakeTorqueNm : T.RearBrakeTorqueNm;
		if (Brake > 0.f)
		{
			Move->SetWheelMaxBrakeTorque(i, Brake);
		}
	}

	// 4) Centro de masas a la altura indicada sobre el plano de apoyo de las ruedas y, si se pide, en el punto de la
	//    batalla que da el reparto de pesos del coche real.
	const float TargetH = (IsHeavyVehicle() && T.HeavyVehicleCenterOfMassHeightCm > 0.f) ? T.HeavyVehicleCenterOfMassHeightCm : T.CenterOfMassHeightCm;
	FBodyInstance* BI = SkMesh->GetBodyInstance();
	float FrontAxleX = 0.f, RearAxleX = 0.f;
	{
		int32 NF = 0, NR = 0;
		for (int32 i = 0; i < NW; ++i)
		{
			if (WheelX[i] > MeanX) { FrontAxleX += WheelX[i]; ++NF; }
			else { RearAxleX += WheelX[i]; ++NR; }
		}
		FrontAxleX = NF > 0 ? FrontAxleX / NF : 0.f;
		RearAxleX = NR > 0 ? RearAxleX / NR : 0.f;
	}
	const bool bAxlesKnown = BonesFound == NW && NW >= 4 && FrontAxleX - RearAxleX > 100.f;
	if (BI && BI->IsValidBodyInstance() && WheelBottom < TNumericLimits<float>::Max())
	{
		const FVector ComLocal = SkMesh->GetComponentTransform().InverseTransformPosition(SkMesh->GetCenterOfMass());
		FVector Nudge = BI->COMNudge;
		bool bChanged = false;
		if (TargetH > 0.f)
		{
			Nudge.Z += TargetH - (ComLocal.Z - WheelBottom);
			bChanged = true;
		}
		if (T.FrontAxleLoadFraction > 0.f && bAxlesKnown)
		{
			const float TargetX = RearAxleX + FMath::Clamp(T.FrontAxleLoadFraction, 0.3f, 0.8f) * (FrontAxleX - RearAxleX);
			Nudge.X += TargetX - ComLocal.X;
			bChanged = true;
		}
		if (bChanged)
		{
			SkMesh->SetCenterOfMass(Nudge);
		}
	}

	// 4b) Carga de cada rueda para el agarre segun el reparto de pesos. Chaos la calcula al crear el vehiculo (RestingForce,
	//     que es la que usa el agarre con WheelLoadRatio = 0) suponiendo que el centro de masas esta en el origen del mesh:
	//     mover el centro de masas cambia el cabeceo pero no el reparto del agarre entre ejes. Esa configuracion es la del
	//     objeto por defecto de cada clase de rueda (la comparten los coches del mismo modelo, todos con el mismo valor).
	if (T.FrontAxleLoadFraction > 0.f && bAxlesKnown && T.bStaticWheelLoadForGrip && GetWorld())
	{
		const float F = FMath::Clamp(T.FrontAxleLoadFraction, 0.3f, 0.8f);
		const float WeightUE = Move->Mass * -GetWorld()->GetGravityZ();
		TMap<UChaosVehicleWheel*, int32> ClassAxle; // 1 delante, 2 detras, 3 los dos
		int32 NF = 0, NR = 0;
		for (int32 i = 0; i < NW; ++i)
		{
			UChaosVehicleWheel* CDO = Move->WheelSetups[i].WheelClass ? Move->WheelSetups[i].WheelClass.GetDefaultObject() : nullptr;
			const bool bF = WheelX[i] > MeanX;
			(bF ? NF : NR)++;
			if (CDO)
			{
				ClassAxle.FindOrAdd(CDO) |= bF ? 1 : 2;
			}
		}
		bool bShared = false;
		for (const TPair<UChaosVehicleWheel*, int32>& P : ClassAxle)
		{
			bShared |= P.Value == 3;
		}
		if (bShared || NF == 0 || NR == 0)
		{
			UE_LOG(LogTrafficPhysics, Warning, TEXT("%s: las ruedas delanteras y traseras comparten clase: no se puede aplicar el reparto de pesos al agarre."),
				*GetClass()->GetName());
		}
		else
		{
			for (const TPair<UChaosVehicleWheel*, int32>& P : ClassAxle)
			{
				const float PerWheel = P.Value == 1 ? WeightUE * F / NF : WeightUE * (1.f - F) / NR;
				// OJO: GetPhysicsSuspensionConfig() vuelve a rellenar la configuracion desde las propiedades de la rueda
				// (WheelLoadRatio vuelve a 0,5): hay que reponer la carga estatica despues de cada llamada.
				Chaos::FSimpleSuspensionConfig& Cfg = const_cast<Chaos::FSimpleSuspensionConfig&>(P.Key->GetPhysicsSuspensionConfig());
				Cfg.RestingForce = PerWheel;
				Cfg.WheelLoadRatio = 0.f;
			}
		}
	}

	// 5) Aviso de assets: si el cuerpo fisico llega a la altura de apoyo de las ruedas, la carroceria se apoya
	//    en el suelo y la suspension no carga (el coche no se mueve). Pasa con cajas autogeneradas de toda la malla.
	if (BI && BI->IsValidBodyInstance() && WheelBottom < TNumericLimits<float>::Max())
	{
		float BodyMinZ = TNumericLimits<float>::Max();
		for (FBodyInstance* B : SkMesh->Bodies)
		{
			if (B && B->IsValidBodyInstance())
			{
				const FBox Box = B->GetBodyBounds();
				for (int32 c = 0; c < 8; ++c)
				{
					const FVector Corner((c & 1) ? Box.Max.X : Box.Min.X, (c & 2) ? Box.Max.Y : Box.Min.Y, (c & 4) ? Box.Max.Z : Box.Min.Z);
					BodyMinZ = FMath::Min(BodyMinZ, (float)SkMesh->GetComponentTransform().InverseTransformPosition(Corner).Z);
				}
			}
		}
		if (BodyMinZ < WheelBottom + 5.f)
		{
			UE_LOG(LogTrafficPhysics, Warning,
				TEXT("%s: el cuerpo fisico de %s baja hasta %.0f cm y las ruedas apoyan a %.0f cm: la carroceria toca el suelo y el coche no rodara. Corrige el physics asset (caja de chasis desde ~20 cm sobre el suelo)."),
				*GetClass()->GetName(), SkMesh->GetPhysicsAsset() ? *SkMesh->GetPhysicsAsset()->GetName() : TEXT("?"), BodyMinZ, WheelBottom);
		}
	}
}

FTrafficEngineVoiceConfig ATrafficCar::BuildEngineVoiceConfig() const
{
	FTrafficEngineVoiceConfig C;
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	const float MaxRpm = Move ? Move->EngineSetup.MaxRPM : 6000.f;
	const float Idle = Move ? Move->EngineSetup.EngineIdleRPM : 800.f;
	const float MaxTorque = Move ? Move->EngineSetup.MaxTorque : 300.f;

	ETrafficEngineSoundType Type = EngineSound.EngineType;
	if (Type == ETrafficEngineSoundType::Auto)
	{
		if (IsHeavyVehicle() || MaxRpm <= 5200.f)
		{
			Type = ETrafficEngineSoundType::Diesel4;
		}
		else if (MaxTorque >= 400.f && MaxRpm >= 7500.f)
		{
			Type = ETrafficEngineSoundType::PetrolV8CrossPlane;
		}
		else
		{
			Type = ETrafficEngineSoundType::PetrolInline4;
		}
	}
	C.IdleRpm = Idle;
	C.MaxRpm = MaxRpm;
	C.bCrossPlaneV8 = Type == ETrafficEngineSoundType::PetrolV8CrossPlane;
	C.bDiesel = Type == ETrafficEngineSoundType::Diesel4;
	C.Cylinders = C.bCrossPlaneV8 ? 8 : 4;
	C.bHybridElectric = EngineSound.bHybridElectricAtLowSpeed;
	C.HybridMaxKmh = EngineSound.HybridElectricMaxKmh;
	C.Seed = GetUniqueID() * 7919u + 13u;
	// Cada coche con su escape un poco distinto (dos coches iguales no suenan clavados).
	FRandomStream R((int32)C.Seed);
	const float BaseLenM = EngineSound.ExhaustLengthCm > 0.f ? EngineSound.ExhaustLengthCm / 100.f
		: (C.bDiesel ? 2.6f : (C.bCrossPlaneV8 ? 2.0f : 2.2f));
	C.ExhaustLengthM = BaseLenM * R.FRandRange(0.9f, 1.1f);
	C.Loudness = FMath::Pow(10.f, EngineSound.LoudnessDb / 20.f) * (C.bDiesel ? 1.05f : 1.f);
	return C;
}

void ATrafficCar::GetEngineSoundInput(float& OutRpm, float& OutLoad, float& OutSpeedKmh) const
{
	OutSpeedKmh = FMath::Abs(GetForwardSpeedKmh());
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	if (!Move)
	{
		OutRpm = 800.f;
		OutLoad = 0.f;
		return;
	}
	const float Idle = Move->EngineSetup.EngineIdleRPM;
	if (!bKinematicLOD)
	{
		OutRpm = Move->GetEngineRotationSpeed();
		OutLoad = Move->GetThrottleInput();
	}
	else
	{
		// Cinematico (sin motor de Chaos): rpm de la velocidad con la marcha que llevaria la caja yendo tranquilo.
		const TArray<float>& Ratios = Move->TransmissionSetup.ForwardGearRatios;
		const float RadiusCm = (Move->Wheels.Num() > 0 && Move->Wheels[0]) ? FMath::Max(10.f, Move->Wheels[0]->WheelRadius) : 33.f;
		const float WheelRpm = FMath::Abs(GetForwardSpeedCmps()) / (2.f * PI * RadiusCm) * 60.f;
		const float Final = FMath::Max(0.01f, Move->TransmissionSetup.FinalRatio);
		const float Up = Move->EngineSetup.MaxRPM * PhysicsTuning.UpshiftLightRpmFraction * 1.2f;
		float Rpm = Idle;
		for (int32 g = 0; g < Ratios.Num(); ++g)
		{
			Rpm = WheelRpm * Ratios[g] * Final;
			if (Rpm <= Up)
			{
				break;
			}
		}
		OutRpm = Rpm;
		OutLoad = KinematicThrottle;
	}
	OutRpm = FMath::Max(OutRpm, Idle);
}

void ATrafficCar::ApplyTireFriction(bool bBraking)
{
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	if (!Move)
	{
		return;
	}
	const FTrafficPhysicsTuning& T = PhysicsTuning;
	const float DefaultFriction = FMath::Max((GEngine && GEngine->DefaultPhysMaterial) ? GEngine->DefaultPhysMaterial->Friction : 0.7f, 0.05f);
	const int32 NW = FMath::Min(Move->Wheels.Num(), TuningWheelIsFront.Num());
	for (int32 i = 0; i < NW; ++i)
	{
		const float AxleMu = TuningWheelIsFront[i] ? T.FrontTireMu : T.RearTireMu;
		const float Mu = (bBraking && T.BrakingTireMu > 0.f) ? T.BrakingTireMu : AxleMu;
		if (Mu > 0.f)
		{
			Move->SetWheelFrictionMultiplier(i, Mu / DefaultFriction);
		}
	}
}

void ATrafficCar::UpdateBrakingGrip()
{
	if (!bPhysicsTuningApplied || PhysicsTuning.BrakingTireMu <= 0.f || bKinematicLOD)
	{
		return;
	}
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	if (!Move)
	{
		return;
	}
	// Con histeresis: entra al pisar fuerte y sale al soltar casi del todo (dos cambios por frenada).
	const float Brake = Move->GetBrakeInput();
	const bool bWant = bBrakingGripActive ? Brake > 0.15f : Brake > 0.3f;
	if (bWant != bBrakingGripActive)
	{
		bBrakingGripActive = bWant;
		ApplyTireFriction(bWant);
	}
}

void ATrafficCar::UpdateAIGearbox(float DeltaTime)
{
	UChaosWheeledVehicleMovementComponent* Move = Cast<UChaosWheeledVehicleMovementComponent>(GetVehicleMovementComponent());
	if (!Move || !GetWorld())
	{
		return;
	}
	const float SpeedCmps = GetForwardSpeedCmps();
	const int32 Gear = Move->GetCurrentGear();

	// Parado (o casi): primera. La automatica de Chaos no reduce al parar (al ralenti el motor no baja de las rpm de
	// reduccion) y los coches arrancaban en 2a con poco par: segundos de retraso en cada cola.
	if (FMath::Abs(SpeedCmps) < 100.f)
	{
		// (En punto muerto solo con la caja de la IA: con la automatica de Chaos el arranque ya engrana.)
		if (Gear > 1 || (Gear == 0 && bAIGearboxActive))
		{
			Move->SetTargetGear(1, true);
		}
		AIShiftPedal = 0.f;
		return;
	}
	if (!bAIGearboxActive || bKinematicLOD || SpeedCmps < 0.f)
	{
		return;
	}

	const TArray<float>& Ratios = Move->TransmissionSetup.ForwardGearRatios;
	const int32 N = Ratios.Num();
	if (N < 2)
	{
		return;
	}
	// En marcha y en punto muerto (coche que aparece ya en marcha, o vuelve de cinematico): la marcha que toca a esa
	// velocidad (la mas larga que deja el motor por encima de 1,5 x ralenti). Antes se quedaba en punto muerto pisando a
	// fondo y perdia velocidad.
	if (Gear < 1 || Gear > N)
	{
		const float RadiusCm = (Move->Wheels.Num() > 0 && Move->Wheels[0]) ? FMath::Max(10.f, Move->Wheels[0]->WheelRadius) : 33.f;
		const float WheelRpm = SpeedCmps / (2.f * PI * RadiusCm) * 60.f;
		const float Final = FMath::Max(0.01f, Move->TransmissionSetup.FinalRatio);
		const float MinRpm = Move->EngineSetup.EngineIdleRPM * 1.5f;
		int32 Best = 1;
		for (int32 g = 1; g <= N; ++g)
		{
			if (WheelRpm * Ratios[g - 1] * Final >= MinRpm)
			{
				Best = g;
			}
		}
		Move->SetTargetGear(Best, true);
		AILastShiftSec = GetWorld()->GetTimeSeconds();
		return;
	}
	const FTrafficPhysicsTuning& T = PhysicsTuning;

	// Pie del conductor suavizado (~0,5 s): un toque de acelerador no debe provocar una reduccion.
	// (~1 s: los toques a fondo del controlador de pedales al arrancar no son "pisar a fondo").
	AIShiftPedal = FMath::FInterpTo(AIShiftPedal, FMath::Clamp(Move->GetThrottleInput(), 0.f, 1.f), DeltaTime, 1.f);
	const float Now = GetWorld()->GetTimeSeconds();
	const float MaxRpm = FMath::Max(1000.f, Move->EngineSetup.MaxRPM);
	// Rpm que corresponden a la velocidad del coche en la marcha actual (como la centralita de una automatica, que
	// mira el eje de salida): las del motor se disparan si la rueda patina al arrancar a fondo y la caja subia de
	// marcha a 13 km/h y volvia a reducir al dejar de patinar.
	const float WheelRadiusCm = (Move->Wheels.Num() > 0 && Move->Wheels[0]) ? FMath::Max(10.f, Move->Wheels[0]->WheelRadius) : 33.f;
	const float WheelRpm = SpeedCmps / (2.f * PI * WheelRadiusCm) * 60.f;
	const float Final = FMath::Max(0.01f, Move->TransmissionSetup.FinalRatio);
	const float Rpm = FMath::Max(Move->EngineSetup.EngineIdleRPM, WheelRpm * Ratios[Gear - 1] * Final);
	// Al corte o por debajo del ralenti (p. ej. al volver de cinematico con la marcha que tenia): cambia sin esperar.
	const bool bOutOfRange = Rpm > MaxRpm * 0.97f || Rpm < Move->EngineSetup.EngineIdleRPM * 0.9f;
	if (!bOutOfRange && Now - AILastShiftSec < T.MinShiftIntervalSec)
	{
		return;
	}
	// Cubica: con pie normal (0,3-0,6) cambia a 2000-3000 rpm como un conductor de ciudad; solo estira a fondo.
	const float P2 = AIShiftPedal * AIShiftPedal * AIShiftPedal;
	// Con poco pie cambia como mucho a traffic.Gearbox.LightUpshiftMaxRpm (un motor de corte alto, como el V8 del RS4,
	// no tiene por que ir a 3000 rpm por ciudad).
	const float LightUp = FMath::Min(MaxRpm * T.UpshiftLightRpmFraction, FMath::Max(1200.f, CVarTrafficLightUpshiftMaxRpm.GetValueOnGameThread()));
	const float UpRpm = FMath::Lerp(LightUp, MaxRpm * T.UpshiftFullRpmFraction, P2);
	const float DownRpm = FMath::Max(Move->EngineSetup.EngineIdleRPM * 1.3f,
		MaxRpm * FMath::Lerp(T.DownshiftLightRpmFraction, T.DownshiftFullRpmFraction, P2));
	const float Cur = FMath::Max(0.01f, Ratios[Gear - 1]);

	// Frenando no sube de marcha (al levantar el pie a 100 km/h subia 3a-4a-5a en plena frenada y luego reducia de golpe).
	const bool bBraking = Move->GetBrakeInput() > 0.1f;
	if (Gear < N && Rpm > UpRpm && !bBraking)
	{
		// Solo si tras subir no queda por debajo de la reduccion (evita subir y bajar en bucle).
		if (Rpm * Ratios[Gear] / Cur > DownRpm * 1.1f)
		{
			Move->SetTargetGear(Gear + 1, true);
			AILastShiftSec = Now;
		}
	}
	else if (Gear > 1 && Rpm < DownRpm)
	{
		// Sin pasarse de vueltas al reducir.
		if (Rpm * Ratios[Gear - 2] / Cur < MaxRpm * 0.95f)
		{
			Move->SetTargetGear(Gear - 1, true);
			AILastShiftSec = Now;
		}
	}
}

FBox ATrafficCar::GetVisualBoxInMeshSpace(const USkeletalMeshComponent* SkMesh)
{
	FBox Box(ForceInit);
	const USkeletalMesh* Asset = SkMesh ? SkMesh->GetSkeletalMeshAsset() : nullptr;
	if (!Asset)
	{
		return Box;
	}
	Box = Asset->GetImportedBounds().GetBox();

	const AActor* Owner = SkMesh->GetOwner();
	if (!Owner)
	{
		return Box;
	}
	const FTransform MeshToWorld = SkMesh->GetComponentTransform();
	TInlineComponentArray<UStaticMeshComponent*> Parts(Owner);
	for (const UStaticMeshComponent* Part : Parts)
	{
		if (!Part || !Part->GetStaticMesh() || Part->IsUsingAbsoluteLocation()
			|| !Part->ComponentHasTag(UTrafficVehicleLightsComponent::VisualTag))
		{
			continue;
		}
		const FTransform PartToMesh = Part->GetComponentTransform().GetRelativeTransform(MeshToWorld);
		Box += Part->GetStaticMesh()->GetBoundingBox().TransformBy(PartToMesh);
	}
	return Box;
}

void ATrafficCar::MeasureVehicleLengthFromMesh()
{
	if (!bMeasureVehicleLengthFromMesh)
	{
		return;
	}
	USkeletalMeshComponent* SkMesh = GetMesh();
	USkeletalMesh* Asset = SkMesh ? SkMesh->GetSkeletalMeshAsset() : nullptr;
	if (!Asset)
	{
		return;
	}
	// Largo en la direccion de avance del actor (por si el mesh estuviera girado respecto al actor).
	const FVector Size = GetVisualBoxInMeshSpace(SkMesh).GetSize() * SkMesh->GetComponentScale().GetAbs();
	const FVector FwdLocal = SkMesh->GetComponentTransform().InverseTransformVectorNoScale(GetActorForwardVector());
	const float LengthCm = FMath::Abs(Size.X * FwdLocal.X) + FMath::Abs(Size.Y * FwdLocal.Y) + FMath::Abs(Size.Z * FwdLocal.Z);
	if (LengthCm < 250.f || LengthCm > 2500.f)
	{
		UE_LOG(LogTrafficPhysics, Warning, TEXT("%s: longitud medida del mesh fuera de rango (%.0f cm); se mantiene %.0f"),
			*GetName(), LengthCm, VehicleLengthCm);
		return;
	}
	if (FMath::Abs(LengthCm - VehicleLengthCm) > 20.f)
	{
		UE_LOG(LogTrafficPhysics, Log, TEXT("%s: longitud %.0f cm medida del mesh (Blueprint: %.0f)"), *GetName(), LengthCm, VehicleLengthCm);
	}
	VehicleLengthCm = LengthCm;
}
