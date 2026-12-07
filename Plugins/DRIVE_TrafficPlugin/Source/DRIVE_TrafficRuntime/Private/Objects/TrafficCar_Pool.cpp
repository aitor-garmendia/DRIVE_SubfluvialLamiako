// ATrafficCar -- Pooling: activacion, desactivacion y reseteo de estado.
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Objects/TrafficPoolManager.h"
#include "Components/TrafficIntersectionController.h"
#include "Components/TrafficRoundaboutController.h"
#include "Components/TrafficVehicleLightsComponent.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Subsystems/TrafficMetricsSubsystem.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Subsystems/TrafficSettings.h"
#include "TrafficCarPrivate.h"

using namespace TrafficCarPrivate;

void ATrafficCar::SetVehiclePhysicsSleepingState(bool bSleeping)
{
	UPrimitiveComponent* PrimitiveRoot = Cast<UPrimitiveComponent>(GetRootComponent());
	if (!PrimitiveRoot)
	{
		return;
	}

	PrimitiveRoot->SetPhysicsLinearVelocity(FVector::ZeroVector);
	PrimitiveRoot->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);

	if (bSleeping)
	{
		PrimitiveRoot->PutAllRigidBodiesToSleep();
	}
	else
	{
		PrimitiveRoot->WakeAllRigidBodies();
	}
}

void ATrafficCar::ResetTrafficState()
{
	// Coche reciclado: su memoria de posicion en las splines ya no vale (aparece en otro sitio).
	for (FSplineKeyHint& H : SplineKeyHints)
	{
		H.Spline = nullptr;
		H.Key = -1.f;
	}
	VehicleLeader = nullptr;
	ThrottleIntegral = 0.f;
	SteerIntegral = 0.f;
	HighwayIntentLane = nullptr;
	HighwayIntentStartSec = -1.f;
	HighwayLastCancelSec = -BIG_NUMBER;

	PreviousSpline = nullptr;
	PendingTargetLane = nullptr;
	PendingTargetS = -1.f;

	PendingNextRoad = nullptr;
	bRoadTransitionInProgress = false;

	LaneChangeState = ELaneChangeState::None;
	LaneChangeCooldown = 0.f;
	LaneChangeEvalTimer = 0.f;
	LaneChangeProgress = 1.0f;
	LaneChangeStartTime = 0.f;

	LastLaneChangeWorldTime = -BIG_NUMBER;
	LastLaneChangeS = -BIG_NUMBER;

	CurrentLaneEnterTime = -BIG_NUMBER;
	CurrentLaneEnterS = -BIG_NUMBER;
	bAllowLongLeftLaneCruise = false;

	bEndStopActive = false;
	YawDelta = 0.f;
	OffsetTangentLocation = FVector::ZeroVector;
	TargetSpeedKmh = 0.f;
	bReturnToPoolRequested = false;

	bMergeReservationGranted = false;
	ReservedMergeTargetS = -1.f;
	MergeConflictCar = nullptr;
	bOwnsMergeSlot = false;
	MergeSlotAcquireTime = -BIG_NUMBER;

	PlannedNextRoad = nullptr;
	PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
	DesiredExitRoad = nullptr;
	bHasActiveIntersectionOccupancy = false;
	ReleaseIntersectionReservation();

	RoundaboutDriveState = ERoundaboutDriveState::None;
	ActiveRoundaboutController = nullptr;
	DesiredRoundaboutExitRoad = nullptr;
	ClearRoundaboutPlan();
	RbPlanCheckedRoad = nullptr;

	RoundaboutEntryStartSOnRing = -1.f;
	RoundaboutEntryStartTime = -BIG_NUMBER;

	LastLowTTCEventTime = -BIG_NUMBER;
	LastMinDistanceEventTime = -BIG_NUMBER;
	LastEmergencyBrakeEventTime = -BIG_NUMBER;
	LastOverspeedEventTime = -BIG_NUMBER;
	LastOverlapEventTime = -BIG_NUMBER;
}

void ATrafficCar::ActivateFromPool(ASplineRoad* InRoad, float InDistanceAlongSplineCm, ATrafficPoolManager* InPoolOwner)
{
	if (!InRoad || !InRoad->Spline || !InRoad->VehicleList)
	{
		return;
	}

	PoolOwner = InPoolOwner;

	ResetTrafficState();
	ApplySpawnSpeedProfile();
	RandomizeDriverProfile();

	bAllowLongLeftLaneCruise =
		!IsHeavyVehicle() &&
		FMath::FRand() <= FMath::Clamp(LongLeftLaneCruiseChance, 0.f, 1.f);

	bReturnToPoolRequested = false;
	SpawnTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	SplineActor = InRoad;
	DefaultSpline = InRoad;
	PreferredCruiseLane = FindRightMostLaneFrom(InRoad);

	const float ClampedS = FMath::Clamp(InDistanceAlongSplineCm, 0.f, InRoad->Spline->GetSplineLength());

	CurrentLaneEnterTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	CurrentLaneEnterS = ClampedS;
	const FVector BaseLocation = InRoad->Spline->GetLocationAtDistanceAlongSpline(ClampedS, ESplineCoordinateSpace::World);

	FRotator SpawnRotation = InRoad->Spline->GetRotationAtDistanceAlongSpline(ClampedS, ESplineCoordinateSpace::World);
	SpawnRotation.Pitch = 0.f;
	SpawnRotation.Roll = 0.f;

	const FVector SpawnLocation = BaseLocation + FVector(0.f, 0.f, PoolSpawnZOffsetCm);

	SetActorEnableCollision(false);
	SetActorHiddenInGame(false);

	SetActorLocationAndRotation(
		SpawnLocation,
		SpawnRotation,
		false,
		nullptr,
		ETeleportType::TeleportPhysics
	);

	SetVehiclePhysicsSleepingState(false);

	if (MoveComp)
	{
		MoveComp->Activate();
		MoveComp->SetComponentTickEnabled(true);
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(0.f);
		MoveComp->SetHandbrakeInput(false);
		MoveComp->SetSteeringInput(0.f);
	}
	PedalIntegralCmps2 = 0.f;
	LastPedalCmd = 0.f;
	LastPedalCmdFrame = 0;

	SetActorEnableCollision(true);
	SetActorTickEnabled(true);

	bPoolActive = true;
	if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
	{
		Registry->RequestLODUpdate();
	}
	GatherVehicleData(EUpdateMode::Register);
	// Coche reciclado: luces del estado nuevo (sin freno retenido ni intermitente del recorrido anterior).
	if (UTrafficVehicleLightsComponent* Lights = FindComponentByClass<UTrafficVehicleLightsComponent>())
	{
		Lights->RefreshNow();
	}
}

void ATrafficCar::DeactivateToPool()
{
	// El pool espera un coche con fisica (solo dormida): salir del modo cinematico primero.
	if (bKinematicLOD)
	{
		SetKinematicLOD(false);
	}

	// Vuelve a actualizarse cada fotograma (el registro lo baja otra vez si sale lejos y sin verse).
	SetActorTickInterval(0.f);

	// Registro de glorietas: al reaparecer en otro sitio no es un cambio de anillo.
	RbxLastRing = nullptr;
	RbxResetPass();
	RbxEnteredFrom = nullptr;
	RbxSignalUntil = -1.f;
	RbxSignalRing = nullptr;
	RbxYieldingTo = nullptr;
	RbxEnterSec = -1.f;
	KinematicNoseBlocker = nullptr;

	bReturnToPoolRequested = false;
	PendingNextRoad = nullptr;
	PendingTargetLane = nullptr;
	PreviousSpline = nullptr;
	ReleaseIntersectionReservation();

	if (bRegisteredInVehicleList && SplineActor && SplineActor->VehicleList)
	{
		SplineActor->VehicleList->UnregisterVehicle(this);
	}

	bRegisteredInVehicleList = false;
	bPoolActive = false;
	VehicleLeader = nullptr;
	SplineActor = nullptr;
	DefaultSpline = nullptr;
	PreferredCruiseLane = nullptr;

	if (!MoveComp)
	{
		MoveComp = Cast<UChaosVehicleMovementComponent>(GetVehicleMovementComponent());
	}

	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(1.f);
		MoveComp->SetHandbrakeInput(true);
		MoveComp->SetSteeringInput(0.f);
		MoveComp->Deactivate();
		MoveComp->SetComponentTickEnabled(false);
	}

	ResetTrafficState();

	SetActorTickEnabled(false);
	SetActorEnableCollision(false);
	SetActorHiddenInGame(true);

	SetActorLocation(
		FVector(200000.f, 200000.f, 5000.f),
		false,
		nullptr,
		ETeleportType::TeleportPhysics
	);

	SetVehiclePhysicsSleepingState(true);
}

void ATrafficCar::RequestReturnToPool()
{
	if (bReturnToPoolRequested)
	{
		return;
	}

	bReturnToPoolRequested = true;

	if (PoolOwner.IsValid())
	{
		PoolOwner->ReturnCarToPool(this);
	}
	else
	{
		DeactivateToPool();
	}
}

void ATrafficCar::RebindToNearestSplineFromCurrentLocation()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		DefaultSpline = nullptr;
		SplineActor = nullptr;
		PreferredCruiseLane = nullptr;
		return;
	}

	TArray<ASplineRoad*> SplineActors;
	UGameplayStatics::GetAllActorsOfClass(
		World,
		ASplineRoad::StaticClass(),
		reinterpret_cast<TArray<AActor*>&>(SplineActors)
	);

	if (SplineActors.Num() == 0)
	{
		DefaultSpline = nullptr;
		SplineActor = nullptr;
		PreferredCruiseLane = nullptr;
		return;
	}

	ASplineRoad* Nearest = FindNearestSpline(SplineActors);

	DefaultSpline = Nearest;
	SplineActor = Nearest;
	PreferredCruiseLane = FindRightMostLaneFrom(Nearest);
}

void ATrafficCar::ActivateFromPoolAtTransform(const FTransform& SpawnTransform, ATrafficPoolManager* InPoolOwner)
{
	PoolOwner = InPoolOwner;

	if (IsActorBeingDestroyed() || !GetWorld())
	{
		return;
	}

	if (!MoveComp)
	{
		MoveComp = Cast<UChaosVehicleMovementComponent>(GetVehicleMovementComponent());
	}

	ResetTrafficState();
	ApplySpawnSpeedProfile();
	RandomizeDriverProfile();

	bAllowLongLeftLaneCruise =
		!IsHeavyVehicle() &&
		FMath::FRand() <= FMath::Clamp(LongLeftLaneCruiseChance, 0.f, 1.f);

	bReturnToPoolRequested = false;
	SpawnTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	bPoolActive = false;
	bRegisteredInVehicleList = false;
	VehicleLeader = nullptr;
	SplineActor = nullptr;
	DefaultSpline = nullptr;
	PreferredCruiseLane = nullptr;

	SetActorTickEnabled(false);
	SetActorEnableCollision(false);
	SetActorHiddenInGame(false);

	SetActorTransform(SpawnTransform, false, nullptr, ETeleportType::TeleportPhysics);

	SetVehiclePhysicsSleepingState(false);

	if (MoveComp)
	{
		MoveComp->Activate();
		MoveComp->SetComponentTickEnabled(true);
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(1.f);
		MoveComp->SetHandbrakeInput(true);
		MoveComp->SetSteeringInput(0.f);
	}

	RebindToNearestSplineFromCurrentLocation();

	if (!SplineActor || !SplineActor->Spline || !SplineActor->VehicleList)
	{
		DeactivateToPool();
		return;
	}

	///////////

	const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);

	CurrentLaneEnterTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	CurrentLaneEnterS = S;

	FVector SpawnLocation = SplineActor->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
	FRotator SpawnRotation = SplineActor->Spline->GetRotationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);

	SpawnRotation.Pitch = 0.f;
	SpawnRotation.Roll = 0.f;
	SpawnLocation.Z += PoolSpawnZOffsetCm;

	SetActorLocationAndRotation(
		SpawnLocation,
		SpawnRotation,
		false,
		nullptr,
		ETeleportType::TeleportPhysics
	);

	SetActorEnableCollision(true);

	if (MoveComp)
	{
		MoveComp->SetBrakeInput(0.f);
		MoveComp->SetHandbrakeInput(false);
		MoveComp->SetSteeringInput(0.f);
	}

	bPoolActive = true;
	if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
	{
		Registry->RequestLODUpdate();
	}
	SetActorTickEnabled(true);

	GatherVehicleData(EUpdateMode::Register);
	if (UTrafficVehicleLightsComponent* Lights = FindComponentByClass<UTrafficVehicleLightsComponent>())
	{
		Lights->RefreshNow();
	}
}

void ATrafficCar::SetInitialForwardSpeed(float SpeedCmps)
{
	SpeedCmps = FMath::Max(0.f, SpeedCmps);
	if (UPrimitiveComponent* PrimitiveRoot = Cast<UPrimitiveComponent>(GetRootComponent()))
	{
		PrimitiveRoot->WakeAllRigidBodies();
		PrimitiveRoot->SetPhysicsLinearVelocity(GetActorForwardVector() * SpeedCmps);
	}
	// El control parte de esa velocidad (si no, el objetivo suavizado empezaba en 0 y frenaba a fondo).
	SmoothedTargetSpeedCmps = SpeedCmps;
	PrevPedalTargetCmps = SpeedCmps;
	KinematicSpeedCmps = SpeedCmps;
}
