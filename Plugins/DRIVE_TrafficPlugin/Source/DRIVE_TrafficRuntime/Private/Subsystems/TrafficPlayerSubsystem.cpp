#include "Subsystems/TrafficPlayerSubsystem.h"
#include "Subsystems/TrafficCameraSubsystem.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Components/TrafficUserComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ChaosVehicleMovementComponent.h"
#include "WheeledVehiclePawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/DefaultPawn.h"
#include "GameFramework/FloatingPawnMovement.h"
#include "GameFramework/SpringArmComponent.h"
#include "Camera/CameraComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "InputCoreTypes.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficPlayer, Log, All);

static TAutoConsoleVariable<int32> CVarTrafficPlayerEnable(
	TEXT("traffic.Player.Enable"), 1,
	TEXT("El trafico percibe al vehiculo del jugador (doble invisible del vehiculo poseido). 0 = lo ignora."), ECVF_Default);

TStatId UTrafficPlayerSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficPlayerSubsystem, STATGROUP_Tickables);
}

bool UTrafficPlayerSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTrafficPlayerSubsystem::Deinitialize()
{
	if (PlayerCar || Proxy)
	{
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR RESUMEN choques %d | hueco minimo del coche de detras %.1f m | TTC minimo %.1f s"),
			Hits, MinGapBehindCm < 1e8f ? MinGapBehindCm / 100.f : -1.f, MinTtcBehindSec < 1e8f ? MinTtcBehindSec : -1.f);
	}
	PlayerCar = nullptr;
	Proxy = nullptr;
	Super::Deinitialize();
}

ATrafficCar* UTrafficPlayerSubsystem::GetPlayerTrafficCar() const
{
	return PlayerCar ? PlayerCar.Get() : Proxy.Get();
}

void UTrafficPlayerSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	RunTime += DeltaTime;
	if (!bModeParsed)
	{
		bModeParsed = true;
		FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayer="), Mode);
	}
	if (CVarTrafficPlayerEnable.GetValueOnGameThread() == 0)
	{
		return;
	}
	APlayerController* PC = W->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}
	// El coche de pruebas se crea cuando ya hay carriles y trafico (los escenarios montan a los 0,5 s).
	// Con carril pedido a mano, esperar a que exista: en mapas pesados el nivel de trafico entra varios segundos despues.
	FString WantedLane;
	const bool bWaitLane = !Mode.IsEmpty() && !bSpawnTried && RunTime > 2.f && RunTime < 60.f
		&& FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerLane="), WantedLane) && !FindLaneByName(WantedLane);
	if (!Mode.IsEmpty() && !bSpawnTried && RunTime > 2.f && !bWaitLane)
	{
		bSpawnTried = true;
		if (Mode == TEXT("libre"))
		{
			PlaceFreeCamera();
		}
		else
		{
			SpawnTestCar();
		}
	}
	// V: alterna entre conducir el coche de pruebas y la camara libre (volar: WASD + raton, E/Q sube/baja, Mayus rapido).
	if (!Mode.IsEmpty() && Mode != TEXT("guion") && PC->WasInputKeyJustPressed(EKeys::V))
	{
		ToggleFreeCamera();
	}
	if (FreePawn && PC->GetPawn() == FreePawn && !UTrafficCameraSubsystem::IsEnabled())
	{
		if (UFloatingPawnMovement* Move = Cast<UFloatingPawnMovement>(FreePawn->GetMovementComponent()))
		{
			Move->MaxSpeed = PC->IsInputKeyDown(EKeys::LeftShift) ? 5000.f : 1500.f;
		}
	}
	if (PlayerCar)
	{
		if (Mode == TEXT("guion"))
		{
			UpdateScript(DeltaTime);
		}
		else if (PC->GetPawn() == PlayerCar)
		{
			UpdateKeyboard(DeltaTime);
		}
		else
		{
			PlayerCar->SetPlayerInputs(0.f, 1.f, 0.f, true); // aparcado mientras vuelas
		}
	}
	else
	{
		UpdateProxy(PC->GetPawn());
	}
	UpdateDiagnostics(DeltaTime);
}

ASplineRoad* UTrafficPlayerSubsystem::FindLaneByName(const FString& Part) const
{
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
		if (It->GetActorNameOrLabel() == Part)
		{
			return *It;
		}
	}
	return nullptr;
}

ASplineRoad* UTrafficPlayerSubsystem::FindParallelLane(const ATrafficCar* Car, float SideCm) const
{
	const FVector P = Car->GetActorLocation() + Car->GetActorRightVector() * SideCm;
	const FVector Fwd = Car->GetActorForwardVector().GetSafeNormal2D();
	ASplineRoad* Best = nullptr;
	float BestD = 200.f;
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
		USplineComponent* Sp = It->Spline;
		if (!Sp || *It == Car->SplineActor)
		{
			continue;
		}
		const float Key = Sp->FindInputKeyClosestToWorldLocation(P);
		const float D = FVector::Dist2D(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), P);
		const FVector T = Sp->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).GetSafeNormal2D();
		if (D < BestD && FVector::DotProduct(T, Fwd) > 0.7f)
		{
			BestD = D;
			Best = *It;
		}
	}
	return Best;
}

void UTrafficPlayerSubsystem::SpawnTestCar()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W->GetFirstPlayerController();
	FString ClassPath = TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_SeatLeon.BP_TrafficCar_SeatLeon_C");
	FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerClass="), ClassPath);
	UClass* Cls = LoadClass<ATrafficCar>(nullptr, *ClassPath);
	if (!Cls || !PC)
	{
		UE_LOG(LogTrafficPlayer, Error, TEXT("JUGADOR no se puede crear el coche de pruebas (%s)"), *ClassPath);
		return;
	}
	// Carril de salida: en el guion, el derecho de la autovia; con teclado, el mas cercano al punto de vista.
	ASplineRoad* Lane = Mode == TEXT("guion") ? FindLaneByName(TEXT("Autovia_Der_Resto")) : nullptr;
	float S = 20000.f;
	// Carril y punto de salida a mano (p.ej. dentro de un tunel): -TrafficPlayerLane=Eje30D_T0_C1 -TrafficPlayerS=150 (m)
	FString LaneName;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerLane="), LaneName))
	{
		Lane = FindLaneByName(LaneName);
		float SMeters = 0.f;
		if (FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerS="), SMeters))
		{
			S = SMeters * 100.f;
		}
		if (!Lane)
		{
			UE_LOG(LogTrafficPlayer, Warning, TEXT("JUGADOR no existe el carril %s: se usa el mas cercano"), *LaneName);
		}
		else if (Lane->Spline)
		{
			S = FMath::Clamp(S, 0.f, FMath::Max(0.f, Lane->Spline->GetSplineLength() - 500.f));
		}
	}
	if (!Lane)
	{
		FVector ViewLoc;
		FRotator ViewRot;
		PC->GetPlayerViewPoint(ViewLoc, ViewRot);
		float BestD = BIG_NUMBER;
		for (TActorIterator<ASplineRoad> It(W); It; ++It)
		{
			if (USplineComponent* Sp = It->Spline)
			{
				const float Key = Sp->FindInputKeyClosestToWorldLocation(ViewLoc);
				const float D = FVector::Dist(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), ViewLoc);
				if (D < BestD)
				{
					BestD = D;
					Lane = *It;
					S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
				}
			}
		}
	}
	if (!Lane || !Lane->Spline)
	{
		UE_LOG(LogTrafficPlayer, Error, TEXT("JUGADOR no hay carriles en el nivel"));
		return;
	}
	USplineComponent* Sp = Lane->Spline;
	const float Len = Sp->GetSplineLength();
	// Hueco libre: sin coches a menos de 30 m.
	if (UTrafficVehicleRegistrySubsystem* Reg = UTrafficVehicleRegistrySubsystem::Get(this))
	{
		for (int32 k = 0; k < 40; ++k)
		{
			TArray<ATrafficCar*> Near;
			Reg->QueryCarsInRadius(Sp->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World), 3000.f, Near);
			if (Near.Num() == 0)
			{
				break;
			}
			S = FMath::Fmod(S + 4000.f, FMath::Max(Len - 500.f, 1000.f));
		}
	}
	const FVector P = Sp->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World) + FVector(0, 0, 60.f);
	const FVector Dir = Sp->GetDirectionAtDistanceAlongSpline(S, ESplineCoordinateSpace::World).GetSafeNormal2D();
	const FTransform T(Dir.Rotation(), P);
	ATrafficCar* Car = W->SpawnActorDeferred<ATrafficCar>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AdjustIfPossibleButAlwaysSpawn);
	if (!Car)
	{
		return;
	}
	Car->ControlMode = ETrafficCarControl::PlayerDriven;
	Car->bUsePooling = false;
	Car->bAutoActivateOnBeginPlay = true;
	Car->FinishSpawning(T);
	PlayerCar = Car;

	// Camara de persecucion.
	USpringArmComponent* Arm = NewObject<USpringArmComponent>(Car, TEXT("PlayerArm"));
	Arm->SetupAttachment(Car->GetRootComponent());
	Arm->TargetArmLength = 700.f;
	Arm->SocketOffset = FVector(0.f, 0.f, 230.f);
	Arm->bDoCollisionTest = false;
	// Sin retardo de posicion: con fisica a paso variable hacia ir y venir la camara respecto al coche.
	Arm->bEnableCameraLag = false;
	Arm->bEnableCameraRotationLag = true;
	Arm->CameraRotationLagSpeed = 7.f;
	Arm->bInheritPitch = false;
	Arm->bInheritRoll = false;
	Arm->SetRelativeRotation(FRotator(-10.f, 0.f, 0.f));
	Arm->RegisterComponent();
	UCameraComponent* Cam = NewObject<UCameraComponent>(Car, TEXT("PlayerCam"));
	Cam->SetupAttachment(Arm, USpringArmComponent::SocketName);
	Cam->RegisterComponent();
	// El peon volador del modo de juego basico se guarda para la camara libre (tecla V).
	if (ADefaultPawn* Flyer = Cast<ADefaultPawn>(PC->GetPawn()))
	{
		FreePawn = Flyer;
	}
	PC->Possess(Car);
	if (FreePawn)
	{
		FreePawn->SetActorHiddenInGame(true);
		FreePawn->SetActorEnableCollision(false);
	}
	PC->SetViewTarget(Car);

	if (USkeletalMeshComponent* M = Car->GetMesh())
	{
		M->SetNotifyRigidBodyCollision(true);
		M->OnComponentHit.AddDynamic(this, &UTrafficPlayerSubsystem::OnPlayerHit);
		if (Mode == TEXT("guion"))
		{
			M->SetPhysicsLinearVelocity(Dir * 2200.f); // ya en marcha (~80 km/h), como el trafico
		}
	}
	UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR coche de pruebas (%s) en %s, S=%.0f m, modo %s"),
		*Cls->GetName(), *Lane->GetActorNameOrLabel(), S / 100.f, *Mode);
}

APawn* UTrafficPlayerSubsystem::GetOrSpawnFreePawn(const FVector& Loc, const FRotator& Rot)
{
	if (!IsValid(FreePawn))
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		FreePawn = GetWorld()->SpawnActor<ADefaultPawn>(ADefaultPawn::StaticClass(), Loc, Rot, Params);
	}
	if (FreePawn)
	{
		// Invisible y sin colision: atraviesa paredes y no empuja a los coches.
		FreePawn->SetActorHiddenInGame(true);
		FreePawn->SetActorEnableCollision(false);
		FreePawn->SetActorLocationAndRotation(Loc, Rot, false, nullptr, ETeleportType::TeleportPhysics);
	}
	return FreePawn;
}

void UTrafficPlayerSubsystem::PlaceFreeCamera()
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}
	FVector Loc;
	FRotator Rot;
	PC->GetPlayerViewPoint(Loc, Rot);
	// Mismo punto de salida que el coche: -TrafficPlayerLane=Eje30D_T0_C1 -TrafficPlayerS=20 (m), a 3 m de altura.
	FString LaneName;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerLane="), LaneName))
	{
		ASplineRoad* Lane = FindLaneByName(LaneName);
		if (Lane && Lane->Spline)
		{
			float SMeters = 20.f;
			FParse::Value(FCommandLine::Get(), TEXT("TrafficPlayerS="), SMeters);
			const float S = FMath::Clamp(SMeters * 100.f, 0.f, Lane->Spline->GetSplineLength());
			Loc = Lane->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World) + FVector(0.f, 0.f, 300.f);
			Rot = FRotator(-8.f, Lane->Spline->GetDirectionAtDistanceAlongSpline(S, ESplineCoordinateSpace::World).Rotation().Yaw, 0.f);
		}
		else
		{
			UE_LOG(LogTrafficPlayer, Warning, TEXT("JUGADOR no existe el carril %s: la camara libre sale donde estaba"), *LaneName);
		}
	}
	if (ADefaultPawn* Flyer = Cast<ADefaultPawn>(PC->GetPawn()))
	{
		FreePawn = Flyer;
	}
	if (APawn* Free = GetOrSpawnFreePawn(Loc, Rot))
	{
		if (PC->GetPawn() != Free)
		{
			PC->Possess(Free);
		}
		PC->SetControlRotation(Rot);
	}
	UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR camara libre en %s (WASD + raton, E/Q sube/baja, Mayus rapido)"), *Loc.ToString());
}

void UTrafficPlayerSubsystem::ToggleFreeCamera()
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}
	if (IsValid(PlayerCar) && PC->GetPawn() != PlayerCar)
	{
		PC->Possess(PlayerCar);
		PC->SetViewTarget(PlayerCar);
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR vuelve al coche de pruebas"));
		return;
	}
	FVector Loc;
	FRotator Rot;
	PC->GetPlayerViewPoint(Loc, Rot);
	if (APawn* Free = GetOrSpawnFreePawn(Loc, Rot))
	{
		PC->Possess(Free);
		PC->SetControlRotation(Rot);
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR camara libre (V para volver al coche)"));
	}
}

void UTrafficPlayerSubsystem::UpdateKeyboard(float DeltaTime)
{
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!PC)
	{
		return;
	}
	auto Key = [PC](const FKey& A, const FKey& B) { return PC->IsInputKeyDown(A) || PC->IsInputKeyDown(B); };
	const float Throttle = Key(EKeys::W, EKeys::Up) ? 1.f : 0.f;
	const float Brake = Key(EKeys::S, EKeys::Down) ? 1.f : 0.f;
	// Teclado binario: el volante va con rampa y su tope baja con la velocidad (a 120 km/h, 30 % del giro: con un
	// volante real nadie gira a tope a esa velocidad; a tope el coche se tumbaba).
	const float Kmh = FMath::Abs(PlayerCar->GetForwardSpeedKmh());
	const float MaxSteer = FMath::GetMappedRangeValueClamped(FVector2D(30.f, 120.f), FVector2D(1.f, 0.4f), Kmh);
	const float SteerTarget = ((Key(EKeys::D, EKeys::Right) ? 1.f : 0.f) - (Key(EKeys::A, EKeys::Left) ? 1.f : 0.f)) * MaxSteer;
	SteerSmoothed = FMath::FInterpConstantTo(SteerSmoothed, SteerTarget, DeltaTime, SteerTarget == 0.f ? 3.f : 2.f);
	PlayerCar->SetPlayerInputs(Throttle, Brake, SteerSmoothed, PC->IsInputKeyDown(EKeys::SpaceBar));
}

float UTrafficPlayerSubsystem::PursuitSteer(const ATrafficCar* Car, ASplineRoad* Lane) const
{
	if (!Lane || !Lane->Spline)
	{
		return 0.f;
	}
	USplineComponent* Sp = Lane->Spline;
	const FVector Loc = Car->GetActorLocation();
	const float Len = Sp->GetSplineLength();
	const float S = Sp->GetDistanceAlongSplineAtSplineInputKey(Sp->FindInputKeyClosestToWorldLocation(Loc));
	const float Vms = FMath::Max(5.f, Car->GetForwardSpeedKmh() / 3.6f);
	const float LookCm = FMath::Clamp(Vms * 90.f, 800.f, 3500.f);
	const float TS = S + LookCm;
	FVector Target;
	if (TS <= Len)
	{
		Target = Sp->GetLocationAtDistanceAlongSpline(TS, ESplineCoordinateSpace::World);
	}
	else if (Lane->NextRoads.Num() > 0 && Lane->NextRoads[0] && Lane->NextRoads[0]->Spline)
	{
		USplineComponent* N = Lane->NextRoads[0]->Spline;
		Target = N->GetLocationAtDistanceAlongSpline(FMath::Min(TS - Len, N->GetSplineLength()), ESplineCoordinateSpace::World);
	}
	else
	{
		Target = Sp->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World) +
			Sp->GetDirectionAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World) * (TS - Len);
	}
	// Persecucion pura: angulo de giro para pasar por el punto objetivo (batalla ~2,7 m).
	const FVector Local = Car->GetActorTransform().InverseTransformPositionNoScale(Target);
	const float Alpha = FMath::Atan2(Local.Y, Local.X);
	const float Delta = FMath::Atan2(2.f * 270.f * FMath::Sin(Alpha), LookCm);
	const float A = FMath::Clamp(Delta / FMath::DegreesToRadians(38.f), -1.f, 1.f);
	return FMath::Sign(A) * FMath::Sqrt(FMath::Abs(A)); // Chaos eleva al cuadrado la entrada del volante
}

void UTrafficPlayerSubsystem::UpdateScript(float DeltaTime)
{
	ScriptT += DeltaTime;
	const float V = PlayerCar->GetForwardSpeedKmh();
	float Target = 90.f;
	bool bHard = false;
	const TCHAR* Phase = TEXT("crucero");
	if (ScriptT < 40.f)
	{
		Target = 90.f;
	}
	else if (ScriptT < 55.f)
	{
		Target = 0.f; bHard = true; Phase = TEXT("frenazo hasta parar en el carril");
	}
	else if (ScriptT < 75.f)
	{
		Target = 90.f; Phase = TEXT("arranque");
	}
	else if (ScriptT < 100.f)
	{
		Phase = TEXT("cambio brusco al carril izquierdo");
		if (ScriptPhase < 1)
		{
			ScriptPhase = 1;
			ScriptLane = FindParallelLane(PlayerCar, -350.f);
			UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR t=%.0f cambio brusco de carril a %s"), ScriptT,
				ScriptLane ? *ScriptLane->GetActorNameOrLabel() : TEXT("(ninguno)"));
		}
	}
	else if (ScriptT < 115.f)
	{
		Target = 40.f; Phase = TEXT("frenazo parcial a 40");
	}
	else if (!bScriptDone && ScriptT >= 125.f)
	{
		bScriptDone = true;
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR RESUMEN guion: choques %d | hueco minimo del coche de detras %.1f m | TTC minimo %.1f s"),
			Hits, MinGapBehindCm < 1e8f ? MinGapBehindCm / 100.f : -1.f, MinTtcBehindSec < 1e8f ? MinTtcBehindSec : -1.f);
	}
	float Throttle = 0.f, Brake = 0.f;
	if (bHard)
	{
		Brake = 1.f;
	}
	else if (V < Target)
	{
		Throttle = FMath::Clamp((Target - V) * 0.12f, 0.f, 1.f);
	}
	else
	{
		Brake = FMath::Clamp((V - Target) * 0.06f, 0.f, 1.f);
	}
	// Tras el cambio de carril, en cuanto el coche esta asignado al nuevo, se sigue su carril normal.
	if (ScriptLane && PlayerCar->SplineActor == ScriptLane)
	{
		ScriptLane = nullptr;
	}
	ASplineRoad* Lane = ScriptLane ? ScriptLane : PlayerCar->SplineActor;
	float Steer = PursuitSteer(PlayerCar, Lane);
	// En el frenazo hasta parar, un volantazo al principio: queda cruzado entre dos carriles (los bloquea los dos).
	if (bHard && ScriptT < 41.2f)
	{
		Steer = 0.7f;
	}
	else if (bHard)
	{
		Steer = 0.f;
	}
	PlayerCar->SetPlayerInputs(Throttle, Brake, Steer, false);
	static float LastPhaseLog = -10.f;
	if (ScriptT - LastPhaseLog > 5.f)
	{
		LastPhaseLog = ScriptT;
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR guion t=%.0f fase '%s' objetivo %.0f km/h"), ScriptT, Phase, Target);
	}
}

void UTrafficPlayerSubsystem::UpdateProxy(APawn* Pawn)
{
	const bool bVehicle = Pawn && !Pawn->IsA<ATrafficCar>() &&
		(Pawn->IsA<AWheeledVehiclePawn>() || Pawn->FindComponentByClass<UChaosVehicleMovementComponent>() ||
		 Pawn->FindComponentByClass<UTrafficUserComponent>());
	if (Proxy && (!bVehicle || ProxyTarget.Get() != Pawn))
	{
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR fuera del vehiculo: se retira su doble"));
		Proxy->Destroy();
		Proxy = nullptr;
		ProxyTarget = nullptr;
	}
	if (!bVehicle)
	{
		return;
	}
	if (!Proxy)
	{
		FTransform T = Pawn->GetActorTransform();
		T.SetScale3D(FVector::OneVector);
		ATrafficCar* P = GetWorld()->SpawnActorDeferred<ATrafficCar>(ATrafficCar::StaticClass(), T, nullptr, nullptr,
			ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!P)
		{
			return;
		}
		P->ControlMode = ETrafficCarControl::PlayerProxy;
		P->bUsePooling = false;
		P->bAutoActivateOnBeginPlay = true;
		float LengthCm = 450.f;
		if (const UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(Pawn->GetRootComponent()))
		{
			LengthCm = FMath::Max(300.f, Root->CalcBounds(FTransform::Identity).BoxExtent.X * 2.f);
			// Con carroceria Nanite la malla raiz son solo las ruedas: cuenta tambien la carroceria.
			const FBox VisualBox = ATrafficCar::GetVisualBoxInMeshSpace(Cast<USkeletalMeshComponent>(Root));
			if (VisualBox.IsValid)
			{
				LengthCm = FMath::Max(LengthCm, static_cast<float>(VisualBox.GetSize().X));
			}
		}
		P->VehicleLengthCm = LengthCm;
		P->FinishSpawning(T);
		P->VehicleLengthCm = LengthCm; // BeginPlay puede recalcularla de la malla (el doble no tiene)
		Proxy = P;
		ProxyTarget = Pawn;
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR vehiculo %s detectado: doble para el trafico (%.1f m)"), *Pawn->GetName(), LengthCm / 100.f);
	}
	Proxy->UpdatePlayerProxy(Pawn->GetActorLocation(), Pawn->GetActorRotation(), Pawn->GetVelocity());
}

void UTrafficPlayerSubsystem::UpdateDiagnostics(float DeltaTime)
{
	ATrafficCar* C = GetPlayerTrafficCar();
	if (!C)
	{
		return;
	}
	DiagTimer -= DeltaTime;
	if (DiagTimer > 0.f)
	{
		return;
	}
	DiagTimer = 0.1f;
	UTrafficVehicleRegistrySubsystem* Reg = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Reg)
	{
		return;
	}
	const FVector Loc = C->GetActorLocation();
	const FVector Fwd = C->GetActorForwardVector().GetSafeNormal2D();
	const FVector Right = FVector(-Fwd.Y, Fwd.X, 0.f);
	const float Vp = FVector::DotProduct(C->GetVelocity(), Fwd);
	TArray<ATrafficCar*> Near;
	Reg->QueryCarsInRadius(Loc, 15000.f, Near);
	const ATrafficCar* Behind = nullptr;
	float Gap = BIG_NUMBER;
	for (const ATrafficCar* O : Near)
	{
		if (!O || O == C || O->IsPlayerControlled())
		{
			continue;
		}
		const FVector D = O->GetActorLocation() - Loc;
		const float Along = FVector::DotProduct(D, Fwd);
		const float Lat = FMath::Abs(FVector::DotProduct(D, Right));
		if (Along < 0.f && Lat < 200.f && FVector::DotProduct(O->GetActorForwardVector().GetSafeNormal2D(), Fwd) > 0.85f)
		{
			const float G = -Along - 0.5f * (C->VehicleLengthCm + O->VehicleLengthCm);
			if (G < Gap)
			{
				Gap = G;
				Behind = O;
			}
		}
	}
	float Ttc = BIG_NUMBER;
	float VBehind = 0.f;
	if (Behind)
	{
		VBehind = FVector::DotProduct(Behind->GetVelocity(), Fwd);
		const float Closing = VBehind - Vp;
		if (Closing > 50.f)
		{
			Ttc = FMath::Max(0.f, Gap) / Closing;
		}
		if (RunTime > 8.f)
		{
			MinGapBehindCm = FMath::Min(MinGapBehindCm, Gap);
			MinTtcBehindSec = FMath::Min(MinTtcBehindSec, Ttc);
		}
	}
	static int32 Counter = 0;
	if (++Counter % 10 == 0)
	{
		UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR t=%.0f %.0f km/h carril %s | detras: %s | choques %d"),
			RunTime, Vp * 0.036f, C->SplineActor ? *C->SplineActor->GetActorNameOrLabel() : TEXT("(ninguno)"),
			Behind ? *FString::Printf(TEXT("hueco %.1f m, %.0f km/h, TTC %s"), Gap / 100.f, VBehind * 0.036f,
				Ttc < 1e8f ? *FString::Printf(TEXT("%.1f s"), Ttc) : TEXT("-")) : TEXT("nadie a menos de 150 m"), Hits);
	}
}

void UTrafficPlayerSubsystem::OnPlayerHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit)
{
	const ATrafficCar* Other = Cast<ATrafficCar>(OtherActor);
	if (!Other || Other->IsPlayerControlled())
	{
		return;
	}
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	if (const float* Last = LastHitTime.Find(OtherActor))
	{
		if (Now - *Last < 1.f)
		{
			return;
		}
	}
	LastHitTime.Add(OtherActor, Now);
	++Hits;
	// Diagnostico: ?me tenia el otro como lider o en su sensor? (si no, fallo de deteccion; si si, no pudo frenar)
	const ATrafficCar* Me = GetPlayerTrafficCar();
	const FVector D = Other->GetActorLocation() - (Me ? Me->GetActorLocation() : FVector::ZeroVector);
	UE_LOG(LogTrafficPlayer, Display, TEXT("JUGADOR CHOQUE con %s t=%.0f | el otro %.0f km/h, carril %s, lider %s, sensor %s (hueco %.1f m), %s | yo %.0f km/h, carril %s | el otro esta %s a %.1f m"),
		*Other->GetName(), RunTime, Other->GetForwardSpeedKmh(),
		Other->SplineActor ? *Other->SplineActor->GetActorNameOrLabel() : TEXT("(ninguno)"),
		Other->VehicleLeader == Me ? TEXT("YO") : (Other->VehicleLeader ? *Other->VehicleLeader->GetName() : TEXT("ninguno")),
		Other->SensorBlocker == Me ? TEXT("me ve") : TEXT("no me ve"), Other->SensorGapCm < 1e8f ? Other->SensorGapCm / 100.f : -1.f,
		Other->IsKinematicLOD() ? TEXT("cinematico") : TEXT("fisica"),
		Me ? Me->GetForwardSpeedKmh() : 0.f, Me && Me->SplineActor ? *Me->SplineActor->GetActorNameOrLabel() : TEXT("(sin carril)"),
		Me && FVector::DotProduct(D, Me->GetActorForwardVector()) < 0.f ? TEXT("detras") : TEXT("delante/al lado"), D.Size2D() / 100.f);
}
