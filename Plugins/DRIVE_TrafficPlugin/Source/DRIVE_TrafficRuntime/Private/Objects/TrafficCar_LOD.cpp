// ATrafficCar: registro, caches por frame y LOD de simulacion (fisica Chaos <-> cinematico).
//
// Primera pieza de la division de TrafficCar.cpp por areas. Todo lo que hay aqui es
// independiente de la logica de conduccion: la IA sigue escribiendo acelerador/freno/volante
// en MoveComp, y en modo cinematico esos mismos inputs mueven el coche con un modelo de
// bicicleta en lugar de la simulacion Chaos.

#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"
CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);
#include "Objects/TrafficCar.h"

#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Subsystems/TrafficSettings.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "ChaosVehicleWheel.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"

DECLARE_CYCLE_STAT(TEXT("TrafficCar Kinematic Motion"), STAT_TrafficCarKinematic, STATGROUP_Game);

// Insights, Subfluvial 2026-12-05 (352 de 378 coches en modo simple): cada movimiento de un coche lejano recalculaba sus
// solapes (UpdateOverlaps + consulta de fisica), ~2-3 ms por fotograma, y nada los usa: los avisos de solape del coche
// estan vacios y el "estoy dentro de otro coche" (IsOverlappingOtherTrafficCar) hace su propia consulta.
static TAutoConsoleVariable<int32> CVarTrafficFarOverlaps(
	TEXT("traffic.LOD.SolapesLejos"), 0,
	TEXT("1: los coches en modo simple (lejos, sin fisica) siguen generando eventos de solape al moverse (lo de antes). ")
	TEXT("0: no; vuelven a generarlos al pasar a fisica. Hace falta si algun volumen o TrafficSpawnArea debe notar coches lejanos."),
	ECVF_Default);

// Suelo de los coches en modo simple: perfil de alturas de cada carril (una muestra cada 2 m, trazada una vez) en lugar
// de una traza por coche cada 0,1 s (~50 trazas por fotograma con ~300 coches, 0,5-0,8 ms con la busqueda del punto mas
// cercano del carril). Se calcula la primera vez que lo pide un coche, como mucho un carril por fotograma. Si el coche
// no va por su carril (cambiando, recolocado) o falta el dato, se traza como antes.
static TAutoConsoleVariable<int32> CVarTrafficGroundProfile(
	TEXT("traffic.LOD.SueloPerfil"), 1,
	TEXT("1: los coches en modo simple leen la altura del suelo de un perfil precalculado de su carril. 0: trazan cada vez (lo de antes)."),
	ECVF_Default);

namespace
{
	struct FLaneGroundProfile
	{
		static constexpr float StepCm = 200.f;
		TArray<float> Z;
		TArray<FVector3f> Normal;
		TBitArray<> bValid;
	};

	TMap<TWeakObjectPtr<const ASplineRoad>, FLaneGroundProfile> GGroundProfiles;
	TWeakObjectPtr<const UWorld> GGroundProfilesWorld;
	uint64 GGroundProfileBuiltFrame = MAX_uint64;

	/** Perfil del carril; nullptr si aun no esta (y este fotograma ya se calculo otro). */
	const FLaneGroundProfile* GetLaneGroundProfile(const ASplineRoad* Lane, const UWorld* World)
	{
		if (GGroundProfilesWorld.Get() != World)
		{
			GGroundProfiles.Reset();
			GGroundProfilesWorld = World;
		}
		if (const FLaneGroundProfile* Found = GGroundProfiles.Find(Lane))
		{
			return Found;
		}
		if (GGroundProfileBuiltFrame == GFrameCounter)
		{
			return nullptr;
		}
		GGroundProfileBuiltFrame = GFrameCounter;

		const USplineComponent* Spline = Lane->Spline;
		const float Len = Spline->GetSplineLength();
		const int32 Num = FMath::FloorToInt(Len / FLaneGroundProfile::StepCm) + 2;
		FLaneGroundProfile& P = GGroundProfiles.Add(Lane);
		P.Z.SetNumUninitialized(Num);
		P.Normal.SetNumUninitialized(Num);
		P.bValid.Init(false, Num);

		FCollisionQueryParams Params(SCENE_QUERY_STAT(TrafficGroundProfile), false);
		FCollisionObjectQueryParams ObjectParams;
		ObjectParams.AddObjectTypesToQuery(ECC_WorldStatic);
		for (int32 i = 0; i < Num; ++i)
		{
			const FVector OnLane = Spline->GetLocationAtDistanceAlongSpline(FMath::Min(i * FLaneGroundProfile::StepCm, Len), ESplineCoordinateSpace::World);
			P.Z[i] = OnLane.Z;
			P.Normal[i] = FVector3f::UpVector;
			FHitResult Hit;
			if (!World->LineTraceSingleByObjectType(Hit, OnLane + FVector(0.f, 0.f, 150.f), OnLane - FVector(0.f, 0.f, 800.f), ObjectParams, Params))
			{
				continue;   // sin suelo: el coche traza por su cuenta (como antes)
			}
			P.bValid[i] = true;
			// Misma regla que la traza: lejos de la altura del carril es otro nivel o una pieza oculta; vale el carril.
			if (FMath::Abs(Hit.ImpactPoint.Z - OnLane.Z) <= 200.0)
			{
				P.Z[i] = Hit.ImpactPoint.Z;
				P.Normal[i] = FVector3f(Hit.ImpactNormal.Z > 0.3f ? Hit.ImpactNormal.GetSafeNormal() : FVector::UpVector);
			}
		}
		return &P;
	}
}

bool ATrafficCar::SampleLaneGroundProfile(const FVector& AtLocation, FVector& OutPoint, FVector& OutNormal) const
{
	const ASplineRoad* Lane = SplineActor;
	const UWorld* World = GetWorld();
	if (!Lane || !Lane->Spline || !World || CVarTrafficGroundProfile.GetValueOnGameThread() == 0)
	{
		return false;
	}
	const float S = GetCachedDistanceAlongSpline(Lane->Spline);
	const FVector OnLane = Lane->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
	// Fuera de su carril (cambio de carril, recolocado, otro nivel): mejor la traza.
	if (FVector::Dist2D(OnLane, AtLocation) > 200.0 || FMath::Abs(AtLocation.Z - OnLane.Z) > 300.0)
	{
		return false;
	}
	const FLaneGroundProfile* P = GetLaneGroundProfile(Lane, World);
	if (!P || P->Z.Num() < 2)
	{
		return false;
	}
	const float F = FMath::Clamp(S / FLaneGroundProfile::StepCm, 0.f, float(P->Z.Num() - 1) - KINDA_SMALL_NUMBER);
	const int32 I = FMath::FloorToInt(F);
	if (!P->bValid[I] || !P->bValid[I + 1])
	{
		return false;
	}
	const float A = F - I;
	OutPoint = FVector(AtLocation.X, AtLocation.Y, FMath::Lerp(P->Z[I], P->Z[I + 1], A));
	OutNormal = FVector(A < 0.5f ? P->Normal[I] : P->Normal[I + 1]);
	return true;
}

void ATrafficCar::SetFarOverlapEvents(bool bFar)
{
	if (bFar)
	{
		if (CVarTrafficFarOverlaps.GetValueOnGameThread() != 0)
		{
			return;
		}
		KinematicOverlapComps.Reset();
		TInlineComponentArray<UPrimitiveComponent*> Prims(this);
		for (UPrimitiveComponent* P : Prims)
		{
			if (P && P->GetGenerateOverlapEvents())
			{
				KinematicOverlapComps.Add(P);
				P->SetGenerateOverlapEvents(false);
			}
		}
	}
	else
	{
		for (const TWeakObjectPtr<UPrimitiveComponent>& P : KinematicOverlapComps)
		{
			if (P.IsValid())
			{
				P->SetGenerateOverlapEvents(true);
			}
		}
		KinematicOverlapComps.Reset();
	}
}

// ================= Registro / caches =================

UTrafficVehicleRegistrySubsystem* ATrafficCar::GetRegistry() const
{
	return UTrafficVehicleRegistrySubsystem::Get(this);
}

void ATrafficCar::NotifyLaneActivity()
{
	if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
	{
		Registry->NotifyLaneActivity(this);
	}
}

float ATrafficCar::GetForwardSpeedCmps() const
{
	if (ControlMode == ETrafficCarControl::PlayerProxy)
	{
		return FVector::DotProduct(ProxyVelocity, GetActorForwardVector());
	}
	if (bKinematicLOD)
	{
		return KinematicSpeedCmps;
	}

	return MoveComp ? MoveComp->GetForwardSpeed() : 0.f;
}

float ATrafficCar::FindSplineKeyHinted(const USplineComponent* Spline, const FVector& Location) const
{
	int32 Slot = INDEX_NONE;
	for (int32 i = 0; i < SplineKeyHintSize; ++i)
	{
		if (SplineKeyHints[i].Spline == Spline)
		{
			Slot = i;
			break;
		}
	}
	const int32 NumSeg = Spline->GetNumberOfSplineSegments();
	const bool bLoop = Spline->IsClosedLoop();
	float Key = -1.f;
	if (Slot != INDEX_NONE && NumSeg > 0 && SplineKeyHints[Slot].Key >= 0.f)
	{
		// Ventana de 3 segmentos alrededor del ultimo punto; si el minimo queda en el borde exterior de la ventana, se
		// desplaza hacia alli (el coche avanza o retrocede de segmento). Hasta 8 pasos; si no converge, busqueda completa.
		int32 Center = FMath::Clamp(FMath::FloorToInt(SplineKeyHints[Slot].Key), 0, NumSeg - 1);
		for (int32 Step = 0; Step < 8 && Key < 0.f; ++Step)
		{
			float BestD = BIG_NUMBER, BestK = -1.f;
			int32 BestOff = 0;
			for (int32 Off = -1; Off <= 1; ++Off)
			{
				int32 Seg = Center + Off;
				if (bLoop)
				{
					Seg = ((Seg % NumSeg) + NumSeg) % NumSeg;
				}
				else if (Seg < 0 || Seg >= NumSeg)
				{
					continue;
				}
				const float K = Spline->FindInputKeyOnSegmentClosestToWorldLocation(Location, Seg);
				const float D = FVector::DistSquared(Spline->GetLocationAtSplineInputKey(K, ESplineCoordinateSpace::World), Location);
				if (D < BestD)
				{
					BestD = D;
					BestK = K;
					BestOff = Off;
				}
			}
			if (BestK < 0.f)
			{
				break;
			}
			const float Frac = BestK - FMath::FloorToFloat(BestK);
			const int32 BestSeg = Center + BestOff;
			const bool bAtLaneEnd = !bLoop && ((BestOff < 0 && BestSeg <= 0) || (BestOff > 0 && BestSeg >= NumSeg - 1));
			// Minimo en el segmento central, dentro de uno de los laterales o en un extremo real del carril: vale.
			if (BestOff == 0 || bAtLaneEnd || (BestOff < 0 && Frac > 0.02f) || (BestOff > 0 && Frac < 0.98f))
			{
				// Un minimo local lejano (coche reciclado en otro punto de un anillo, giros en U) no vale: completa.
				Key = BestD < FMath::Square(600.f) ? BestK : -2.f;
				break;
			}
			else
			{
				Center = bLoop ? (((BestSeg % NumSeg) + NumSeg) % NumSeg) : BestSeg;
			}
		}
	}
	if (Key < 0.f)
	{
		CSV_CUSTOM_STAT(TrafficAI, SplineFullSearchCount, 1, ECsvCustomStatOp::Accumulate);
		Key = Spline->FindInputKeyClosestToWorldLocation(Location);
	}
	if (Slot == INDEX_NONE)
	{
		Slot = SplineKeyHintNext;
		SplineKeyHintNext = (SplineKeyHintNext + 1) % SplineKeyHintSize;
		SplineKeyHints[Slot].Spline = Spline;
	}
	SplineKeyHints[Slot].Key = Key;
	return Key;
}

float ATrafficCar::GetCachedDistanceAlongSpline(const USplineComponent* Spline) const
{
	if (!Spline)
	{
		return 0.f;
	}

	const FVector Location = GetActorLocation();

	// Invalida por frame y por posicion (por si el coche se teletransporta o se mueve en
	// modo cinematico dentro del mismo frame).
	if (SplineSCacheFrame != GFrameCounter || SplineSCacheLocation != Location)
	{
		SplineSCacheFrame = GFrameCounter;
		SplineSCacheLocation = Location;
		SplineSCacheNum = 0;
	}

	for (int32 i = 0; i < SplineSCacheNum; ++i)
	{
		if (SplineSCache[i].Spline == Spline)
		{
			return SplineSCache[i].S;
		}
	}

	CSV_SCOPED_TIMING_STAT(TrafficAI, SplineSMiss);
	CSV_CUSTOM_STAT(TrafficAI, SplineSMissCount, 1, ECsvCustomStatOp::Accumulate);
	const float Key = FindSplineKeyHinted(Spline, Location);
	float S = Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
	// Antes del inicio de un carril abierto (cruzando la caja de un cruce, ya asignado al carril de salida): S negativa
	// a lo largo de la tangente de inicio. Recortada a 0, todos los que aun iban por el recorrido interior tenian la
	// misma S, la lista del carril no los ordenaba y nadie tenia lider: en nudos de 30-40 m chocaban en cadena.
	static IConsoleVariable* CVarNegS = IConsoleManager::Get().RegisterConsoleVariable(TEXT("traffic.Lane.NegativeS"), 1,
		TEXT("1 = distancia negativa antes del inicio de un carril abierto (ordena a los coches que cruzan un nudo largo)."));
	if (S < 1.f && !Spline->IsClosedLoop() && CVarNegS->GetInt() != 0)
	{
		const FVector P0 = Spline->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World);
		const FVector T0 = Spline->GetDirectionAtSplinePoint(0, ESplineCoordinateSpace::World);
		const float Along = FVector::DotProduct(Location - P0, T0);
		if (Along < 0.f)
		{
			S = Along;
		}
	}

	const int32 Slot = SplineSCacheNum < SplineSCacheSize ? SplineSCacheNum++ : (SplineSCacheSize - 1);
	SplineSCache[Slot].Spline = Spline;
	SplineSCache[Slot].S = S;

	return S;
}

// ================= LOD cinematico =================

void ATrafficCar::InitKinematicGeometry()
{
	if (bKinematicGeometryInitialized)
	{
		return;
	}

	bKinematicGeometryInitialized = true;

	const UTrafficSettings* Settings = UTrafficSettings::Get();
	KinematicWheelbaseCm = WheelbaseCm > 1.f ? WheelbaseCm : (Settings ? Settings->KinematicDefaultWheelbaseCm : 270.f);
	KinematicMaxSteerDeg = Settings ? Settings->KinematicDefaultMaxSteerDeg : 40.f;

	const UChaosWheeledVehicleMovementComponent* Wheeled = Cast<UChaosWheeledVehicleMovementComponent>(MoveComp);
	const USkeletalMeshComponent* VehicleMesh = GetMesh();
	if (!Wheeled || !VehicleMesh)
	{
		return;
	}

	float FrontXSum = 0.f, RearXSum = 0.f;
	int32 NumFront = 0, NumRear = 0;
	float MaxSteer = 0.f;
	float LowestContactZ = BIG_NUMBER;

	for (const FChaosWheelSetup& Setup : Wheeled->WheelSetups)
	{
		const UChaosVehicleWheel* WheelCDO =
			Setup.WheelClass ? Setup.WheelClass->GetDefaultObject<UChaosVehicleWheel>() : nullptr;

		if (!WheelCDO || Setup.BoneName.IsNone() || VehicleMesh->GetBoneIndex(Setup.BoneName) == INDEX_NONE)
		{
			continue;
		}

		const FVector BoneLocal =
			VehicleMesh->GetSocketTransform(Setup.BoneName, RTS_Component).GetLocation() + Setup.AdditionalOffset;

		LowestContactZ = FMath::Min(LowestContactZ, BoneLocal.Z - WheelCDO->WheelRadius);

		if (WheelCDO->bAffectedBySteering)
		{
			FrontXSum += BoneLocal.X;
			++NumFront;
			MaxSteer = FMath::Max(MaxSteer, WheelCDO->MaxSteerAngle);
		}
		else
		{
			RearXSum += BoneLocal.X;
			++NumRear;
		}
	}

	if (NumFront > 0 && NumRear > 0)
	{
		const float Wheelbase = FMath::Abs(FrontXSum / NumFront - RearXSum / NumRear);
		if (Wheelbase > 50.f)
		{
			KinematicWheelbaseCm = Wheelbase;
		}
	}

	if (MaxSteer > 1.f)
	{
		KinematicMaxSteerDeg = MaxSteer;
	}

	// Altura del origen sobre el suelo deducida de las ruedas (sin compresion de suspension).
	// Se refina midiendo cuando el coche va con fisica y todas las ruedas tocan suelo.
	if (LowestContactZ < BIG_NUMBER && !bKinematicRideHeightMeasured)
	{
		KinematicRideHeightCm = -LowestContactZ;
	}
}

bool ATrafficCar::TraceKinematicGround(const FVector& AtLocation, FVector& OutPoint, FVector& OutNormal, bool bAllowProfile) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	if (bAllowProfile && SampleLaneGroundProfile(AtLocation, OutPoint, OutNormal))
	{
		return true;
	}

	// Empezar poco por encima para no impactar con el techo de un tunel.
	const FVector Start = AtLocation + FVector(0.f, 0.f, 150.f);
	const FVector End = AtLocation - FVector(0.f, 0.f, 800.f);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TrafficKinematicGround), false, this);
	FCollisionObjectQueryParams ObjectParams;
	ObjectParams.AddObjectTypesToQuery(ECC_WorldStatic);

	FHitResult Hit;
	if (!World->LineTraceSingleByObjectType(Hit, Start, End, ObjectParams, Params))
	{
		return false;
	}

	// El suelo de un coche que va por su carril esta a la altura del carril: si no, es otro nivel (el tunel de debajo) o una pieza
	// invisible de otra fase, y el coche se hundia o saltaba al alejarse la camara.
	if (SplineActor && SplineActor->Spline)
	{
		const float Key = SplineActor->Spline->FindInputKeyClosestToWorldLocation(AtLocation);
		const FVector OnLane = SplineActor->Spline->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
		if (FVector::Dist2D(OnLane, AtLocation) < 600.0 && FMath::Abs(Hit.ImpactPoint.Z - OnLane.Z) > 200.0 && FMath::Abs(AtLocation.Z - OnLane.Z) < 300.0)
		{
			OutPoint = FVector(AtLocation.X, AtLocation.Y, OnLane.Z);
			OutNormal = FVector::UpVector;
			return true;
		}
	}
	OutPoint = Hit.ImpactPoint;
	OutNormal = Hit.ImpactNormal.Z > 0.3f ? Hit.ImpactNormal.GetSafeNormal() : FVector::UpVector;
	return true;
}

void ATrafficCar::MeasureRideHeightIfGrounded(float DeltaTime)
{
	if (bKinematicRideHeightMeasured)
	{
		return;
	}

	RideHeightMeasureTimer -= DeltaTime;
	if (RideHeightMeasureTimer > 0.f)
	{
		return;
	}
	RideHeightMeasureTimer = 1.0f;

	const UChaosWheeledVehicleMovementComponent* Wheeled = Cast<UChaosWheeledVehicleMovementComponent>(MoveComp);
	if (!Wheeled || Wheeled->Wheels.Num() == 0)
	{
		return;
	}

	for (int32 i = 0; i < Wheeled->Wheels.Num(); ++i)
	{
		if (!Wheeled->GetWheelState(i).bInContact)
		{
			return;
		}
	}

	if (FMath::Abs(GetVelocity().Z) > 30.f)
	{
		return;
	}

	FVector Point, Normal;
	// Altura medida con traza real: el perfil va por el centro del carril y aqui importa el centimetro.
	if (TraceKinematicGround(GetActorLocation(), Point, Normal, false))
	{
		const float Measured = FVector::DotProduct(GetActorLocation() - Point, Normal);
		if (Measured > -100.f && Measured < 200.f)
		{
			KinematicRideHeightCm = Measured;
			bKinematicRideHeightMeasured = true;
		}
	}
}

bool ATrafficCar::IsOverlappingOtherTrafficCar() const
{
	const UWorld* World = GetWorld();
	const USkeletalMeshComponent* VehicleMesh = GetMesh();
	if (!World || !VehicleMesh)
	{
		return false;
	}

	// Caja orientada a partir de los limites locales del vehiculo entero (no solo de la malla esqueletica, que en
	// los coches Nanite son las ruedas), algo reducida y sin la parte baja (para no contar el suelo ni roces minimos).
	const FBox VisualBox = GetVisualBoxInMeshSpace(VehicleMesh);
	if (!VisualBox.IsValid)
	{
		return false;
	}
	const FBoxSphereBounds Local(VisualBox);
	const FVector Extent(Local.BoxExtent.X * 0.92f, Local.BoxExtent.Y * 0.85f, Local.BoxExtent.Z * 0.6f);
	if (Extent.X < 10.f || Extent.Y < 10.f)
	{
		return false;
	}
	const FTransform& T = VehicleMesh->GetComponentTransform();
	const FVector Center = T.TransformPosition(Local.Origin + FVector(0.f, 0.f, Local.BoxExtent.Z * 0.2f));

	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_Vehicle);
	Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	Objects.AddObjectTypesToQuery(ECC_WorldDynamic);

	FCollisionQueryParams Params(SCENE_QUERY_STAT(TrafficKinematicExitOverlap), false, this);

	TArray<FOverlapResult> Overlaps;
	World->OverlapMultiByObjectType(Overlaps, Center, T.GetRotation(), Objects, FCollisionShape::MakeBox(Extent), Params);
	for (const FOverlapResult& O : Overlaps)
	{
		const ATrafficCar* Other = Cast<ATrafficCar>(O.GetActor());
		if (Other && Other != this && Other->IsPoolActive())
		{
			return true;
		}
	}
	return false;
}

bool ATrafficCar::IsMountedOnOtherCar(float Seconds) const
{
	return bKinematicLOD && KinematicExitBlockedSinceSec >= 0.0 && GetWorld()
		&& GetWorld()->GetTimeSeconds() - KinematicExitBlockedSinceSec > Seconds && IsOverlappingOtherTrafficCar();
}

void ATrafficCar::SetKinematicLOD(bool bEnable)
{
	if (bEnable == bKinematicLOD)
	{
		return;
	}

	USkeletalMeshComponent* VehicleMesh = GetMesh();
	if (!VehicleMesh || !MoveComp)
	{
		return;
	}

	if (bEnable)
	{
		if (!bPoolActive)
		{
			return;
		}

		InitKinematicGeometry();

		KinematicSpeedCmps = FMath::Max(0.f, MoveComp->GetForwardSpeed());
		KinematicThrottle = FMath::Clamp(MoveComp->GetThrottleInput(), 0.f, 1.f);
		KinematicBrake = FMath::Clamp(MoveComp->GetBrakeInput(), 0.f, 1.f);
		KinematicSteer = FMath::Clamp(MoveComp->GetSteeringInput(), -1.f, 1.f);

		bKinematicLOD = true;

		// Sin fisica: el cuerpo pasa a cinematico (sigue colisionando y generando overlaps).
		// La IA sigue escribiendo los inputs "raw" en MoveComp aunque este desactivado.
		MoveComp->Deactivate();
		MoveComp->SetComponentTickEnabled(false);
		VehicleMesh->SetSimulatePhysics(false);

		// Lejos del jugador no hace falta animar ruedas/esqueleto: el tick de la malla
		// esqueletal (animacion + RefreshBoneTransforms) era ~1/3 del coste en el benchmark.
		// Se mantienen colision y overlaps (TrafficSpawnArea usa IsOverlappingActor).
		VehicleMesh->SetComponentTickEnabled(false);
		SetFarOverlapEvents(true);

		bKinematicHasGround = TraceKinematicGround(GetActorLocation(), KinematicGroundPoint, KinematicGroundNormal);
		KinematicGroundTraceTimer = 0.f;

		VehicleMesh->ComponentVelocity = GetActorForwardVector() * KinematicSpeedCmps;
	}
	else
	{
		// Activar la fisica dentro de otro coche provoca una depenetracion violenta (vuelcos,
		// coches montados uno encima de otro). Se espera a que haya hueco, con un limite.
		const UWorld* World = GetWorld();
		const double Now = World ? World->GetTimeSeconds() : 0.0;
		if (bPoolActive && IsOverlappingOtherTrafficCar())
		{
			if (KinematicExitBlockedSinceSec < 0.0)
			{
				KinematicExitBlockedSinceSec = Now;
			}
			// Nunca dentro de otro: salian despedidos. Siguen en modo simple hasta que se separan; si no, los recoloca el
			// generador (IsMountedOnOtherCar).
			return;
		}
		KinematicExitBlockedSinceSec = -1.0;
		LastPhysicsResumeSec = Now;

		const FVector Velocity = GetActorForwardVector() * KinematicSpeedCmps;

		bKinematicLOD = false;

		SetFarOverlapEvents(false);
		VehicleMesh->SetComponentTickEnabled(true);
		VehicleMesh->SetSimulatePhysics(true);
		VehicleMesh->SetPhysicsLinearVelocity(Velocity);
		VehicleMesh->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
		VehicleMesh->WakeAllRigidBodies();

		MoveComp->Activate();
		MoveComp->SetComponentTickEnabled(true);
	}

	// Invalida la cache de s (la posicion puede cambiar en este frame).
	SplineSCacheFrame = MAX_uint64;
}

void ATrafficCar::TickKinematicMotion(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, TickKinematicMotion);
	SCOPE_CYCLE_COUNTER(STAT_TrafficCarKinematic);

	if (!MoveComp || DeltaTime <= 0.f)
	{
		return;
	}

	// Hasta 0,25 s: lejos y sin verse el coche se actualiza a 10-20 Hz (traffic.LOD.TickLejos) y recibe el tiempo acumulado.
	const float Dt = FMath::Min(DeltaTime, 0.25f);
	const UTrafficSettings* Settings = UTrafficSettings::Get();

	// --- Inputs, con las tasas de subida/bajada configuradas en el componente de Chaos ---
	const float RawThrottle = FMath::Clamp(MoveComp->GetThrottleInput(), 0.f, 1.f);
	const float RawBrake = FMath::Clamp(MoveComp->GetBrakeInput(), 0.f, 1.f);
	const float RawSteer = FMath::Clamp(MoveComp->GetSteeringInput(), -1.f, 1.f);

	KinematicThrottle = MoveComp->ThrottleInputRate.InterpInputValue(Dt, KinematicThrottle, RawThrottle);
	KinematicBrake = MoveComp->BrakeInputRate.InterpInputValue(Dt, KinematicBrake, RawBrake);
	KinematicSteer = MoveComp->SteeringInputRate.InterpInputValue(Dt, KinematicSteer, RawSteer);

	// --- Longitudinal ---
	const float MaxAccel = Settings ? Settings->KinematicMaxAccelCmps2 : 300.f;
	const float MaxBrake = Settings ? Settings->KinematicMaxBrakeCmps2 : 800.f;
	const float Coast = Settings ? Settings->KinematicCoastDecelCmps2 : 40.f;

	float Accel = KinematicThrottle * MaxAccel - KinematicBrake * MaxBrake;
	if (KinematicThrottle < 0.01f)
	{
		Accel -= Coast;
	}
	if (MoveComp->GetHandbrakeInput())
	{
		Accel -= MaxBrake;
	}

	KinematicSpeedCmps = FMath::Max(0.f, KinematicSpeedCmps + Accel * Dt);

	// Nunca dentro de otro coche: si el morro lo va a tocar, se para (antes, de lejos, lo atravesaba).
	if (KinematicSpeedCmps > 1.f)
	{
		KinematicNoseBlocker = nullptr;
	}
	if (KinematicSpeedCmps > 1.f)
	{
		if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
		{
			const FVector Loc = GetActorLocation();
			const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
			const FVector Nose = Loc + Fwd * (VehicleLengthCm * 0.5f - 85.f + KinematicSpeedCmps * Dt);
			TArray<ATrafficCar*> Near;
			Registry->QueryCarsInRadius(Loc, 900.f, Near);
			for (const ATrafficCar* O : Near)
			{
				if (!O || O == this || !O->IsPoolActive() || FMath::Abs(O->GetActorLocation().Z - Loc.Z) > 250.0)
				{
					continue;
				}
				const FVector OLoc = O->GetActorLocation();
				const FVector OFwd = O->GetActorForwardVector().GetSafeNormal2D();
				const float Off = FMath::Max(0.f, O->VehicleLengthCm * 0.5f - 85.f);
				bool bHit = false;
				for (const FVector& C : { OLoc, OLoc + OFwd * Off, OLoc - OFwd * Off })
				{
					bHit |= FVector::DistSquared2D(Nose, C) < FMath::Square(165.0) && FVector::DotProduct(C - Nose, Fwd) > 0.0;
				}
				// Si se tocan los dos, sigue el que va delante.
				if (bHit && FVector::DotProduct(OLoc - Loc, Fwd) > FVector::DotProduct(Loc - OLoc, OFwd))
				{
					KinematicSpeedCmps = FMath::Min(KinematicSpeedCmps, FMath::Max(0.f, FVector::DotProduct(O->GetVelocity(), Fwd)));
					KinematicNoseBlocker = O;
				}
			}
		}
	}

	// --- Lateral: modelo de bicicleta con el mismo angulo que aplicaria Chaos ---
	float SteerFactor = 1.f;
	if (const UChaosWheeledVehicleMovementComponent* Wheeled = Cast<UChaosWheeledVehicleMovementComponent>(MoveComp))
	{
		// Curva "giro maximo vs velocidad (MPH)" del vehiculo, normalizada como hace Chaos.
		if (const FRichCurve* Curve = Wheeled->SteeringSetup.SteeringCurve.GetRichCurveConst())
		{
			if (Curve->GetNumKeys() > 0)
			{
				float MinV = 0.f, MaxV = 1.f;
				Curve->GetValueRange(MinV, MaxV);
				const float SpeedMPH = KinematicSpeedCmps * 0.0223694f;
				SteerFactor = MaxV > KINDA_SMALL_NUMBER ? Curve->Eval(SpeedMPH) / MaxV : 1.f;
			}
		}
	}

	// Misma curva de entrada que aplica Chaos al volante (cuadratica por defecto).
	const float AppliedSteer = const_cast<FVehicleInputRateConfig&>(MoveComp->SteeringInputRate).CalcControlFunction(KinematicSteer);
	const float SteerRad = FMath::DegreesToRadians(AppliedSteer * KinematicMaxSteerDeg * SteerFactor);
	const float YawRateRad = KinematicSpeedCmps * FMath::Tan(SteerRad) / FMath::Max(50.f, KinematicWheelbaseCm);

	const FVector CurrentLocation = GetActorLocation();
	const FRotator CurrentRotation = GetActorRotation();

	const float NewYawDeg = CurrentRotation.Yaw + FMath::RadiansToDegrees(YawRateRad * Dt);
	const FVector FlatForward = FRotator(0.f, NewYawDeg, 0.f).Vector();

	FVector NewLocation = CurrentLocation + FlatForward * (KinematicSpeedCmps * Dt);

	// --- Vertical: plano del suelo trazado periodicamente ---
	KinematicGroundTraceTimer -= Dt;
	if (KinematicGroundTraceTimer <= 0.f)
	{
		KinematicGroundTraceTimer = Settings ? Settings->KinematicGroundTraceIntervalSec : 0.1f;

		FVector Point, Normal;
		if (TraceKinematicGround(NewLocation, Point, Normal))
		{
			KinematicGroundPoint = Point;
			KinematicGroundNormal = Normal;
			bKinematicHasGround = true;
		}
	}

	FVector Up = FVector::UpVector;
	if (bKinematicHasGround && KinematicGroundNormal.Z > KINDA_SMALL_NUMBER)
	{
		const FVector& N = KinematicGroundNormal;
		const FVector& P0 = KinematicGroundPoint;

		// Z del plano en (x, y) de la nueva posicion
		const float PlaneZ =
			P0.Z - (N.X * (NewLocation.X - P0.X) + N.Y * (NewLocation.Y - P0.Y)) / N.Z;

		const float TargetZ = PlaneZ + KinematicRideHeightCm / N.Z;
		const float ZAlpha = 1.f - FMath::Exp(-15.f * Dt);
		NewLocation.Z = FMath::Lerp(CurrentLocation.Z, TargetZ, ZAlpha);

		Up = N;
	}

	const FVector ForwardOnPlane = (FlatForward - FVector::DotProduct(FlatForward, Up) * Up).GetSafeNormal();
	const FRotator TargetRotation = FRotationMatrix::MakeFromXZ(
		ForwardOnPlane.IsNearlyZero() ? FlatForward : ForwardOnPlane, Up).Rotator();

	// Yaw directo (lo integra el modelo); pitch/roll suavizados para que no salten al re-trazar.
	FRotator NewRotation = FMath::RInterpTo(CurrentRotation, TargetRotation, Dt, 10.f);
	// El rumbo es el del volante. Con el del plano inclinado, un coche parado en cuesta giraba un poco en cada fotograma y
	// acababa atravesado en el carril.
	NewRotation.Yaw = NewYawDeg;

	SetActorLocationAndRotation(NewLocation, NewRotation, false, nullptr, ETeleportType::None);

	if (USkeletalMeshComponent* VehicleMesh = GetMesh())
	{
		VehicleMesh->ComponentVelocity = ForwardOnPlane * KinematicSpeedCmps;
	}
}
