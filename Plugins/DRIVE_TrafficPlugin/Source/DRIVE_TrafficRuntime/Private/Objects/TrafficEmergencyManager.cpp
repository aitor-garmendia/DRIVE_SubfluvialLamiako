#include "Objects/TrafficEmergencyManager.h"

#include "Objects/TrafficCar.h"
#include "Objects/TrafficPoolManager.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Subsystems/TrafficMetricsSubsystem.h"

#include "Components/SplineComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "TimerManager.h"

ATrafficEmergencyManager::ATrafficEmergencyManager()
{
	PrimaryActorTick.bCanEverTick = true;
}

void ATrafficEmergencyManager::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (!bEmergencyActive || !EmergencyVehicle || !BrokenCar)
	{
		return;
	}

	const float DistToBrokenCar = FVector::Dist2D(
		EmergencyVehicle->GetActorLocation(),
		BrokenCar->GetActorLocation()
	);

	if (DistToBrokenCar <= ArrivalDistanceCm)
	{
		StartFixingIncident();
	}
}

void ATrafficEmergencyManager::ReportIncident(ATrafficCar* InBrokenCar)
{
	if (!InBrokenCar || !InBrokenCar->SplineActor || !InBrokenCar->SplineActor->Spline || !GetWorld())
	{
		return;
	}

	if (bEmergencyActive)
	{
		return;
	}

	BrokenCar = InBrokenCar;
	IncidentLane = InBrokenCar->SplineActor;

	IncidentS = IncidentLane->Spline->GetDistanceAlongSplineAtLocation(
		InBrokenCar->GetActorLocation(),
		ESplineCoordinateSpace::World
	);

	if (UGameInstance* GI = GetWorld()->GetGameInstance())
	{
		if (UTrafficMetricsSubsystem* Metrics =
			GI->GetSubsystem<UTrafficMetricsSubsystem>())
		{
			Metrics->StartIncident(
				BrokenCar,
				ETrafficIncidentType::BrokenVehicle,
				IncidentLane,
				IncidentS,
				false
			);
		}
	}

	BrokenCar->SetBrokenDown();

	bEmergencyActive = true;

	ActivateCorridor();

	GetWorld()->GetTimerManager().SetTimer(
		SpawnEmergencyTimerHandle,
		this,
		&ATrafficEmergencyManager::SpawnEmergencyVehicle,
		EmergencySpawnDelaySec,
		false
	);
}

FTransform ATrafficEmergencyManager::BuildEmergencySpawnTransform() const
{
	if (!IncidentLane || !IncidentLane->Spline)
	{
		return FTransform::Identity;
	}

	const float SpawnS = FMath::Max(
		0.f,
		IncidentS - EmergencySpawnBackDistanceCm
	);

	const FVector SpawnLocation =
		IncidentLane->Spline->GetLocationAtDistanceAlongSpline(
			SpawnS,
			ESplineCoordinateSpace::World
		);

	const FRotator SpawnRotation =
		IncidentLane->Spline->GetRotationAtDistanceAlongSpline(
			SpawnS,
			ESplineCoordinateSpace::World
		);

	return FTransform(
		SpawnRotation,
		SpawnLocation + FVector(0.f, 0.f, 35.f)
	);
}

void ATrafficEmergencyManager::SpawnEmergencyVehicle()
{
	if (!PoolManagerRef || !EmergencyVehicleClass || !BrokenCar)
	{
		return;
	}

	const FTransform SpawnTransform = BuildEmergencySpawnTransform();

	EmergencyVehicle = PoolManagerRef->SpawnPooledCarByClass(
		EmergencyVehicleClass,
		SpawnTransform
	);

	if (!EmergencyVehicle)
	{
		return;
	}

	EmergencyVehicle->bIsEmergencyVehicle = true;
	EmergencyVehicle->bEmergencyCorridorActive = false;
	EmergencyVehicle->SetEmergencyVehicleTarget(BrokenCar);
}

void ATrafficEmergencyManager::ActivateCorridor()
{
	if (!GetWorld())
	{
		return;
	}

	TArray<AActor*> Cars;

	UGameplayStatics::GetAllActorsOfClass(
		GetWorld(),
		ATrafficCar::StaticClass(),
		Cars
	);

	for (AActor* Actor : Cars)
	{
		ATrafficCar* Car = Cast<ATrafficCar>(Actor);

		if (!Car || !Car->IsPoolActive())
		{
			continue;
		}

		if (Car == BrokenCar)
		{
			continue;
		}

		if (!IncidentLane)
		{
			Car->SetEmergencyCorridorActive(true);
			continue;
		}

		const bool bSameLane =
			Car->SplineActor == IncidentLane;

		const bool bLeftParallel =
			IncidentLane->LeftParallel &&
			Car->SplineActor == IncidentLane->LeftParallel;

		const bool bRightParallel =
			IncidentLane->RightParallel &&
			Car->SplineActor == IncidentLane->RightParallel;

		const bool bIncidentIsParallelOfCar =
			Car->SplineActor &&
			(
				Car->SplineActor->LeftParallel == IncidentLane ||
				Car->SplineActor->RightParallel == IncidentLane
			);

		if (bSameLane || bLeftParallel || bRightParallel || bIncidentIsParallelOfCar)
		{
			Car->SetEmergencyCorridorActive(true);
		}
	}
}

void ATrafficEmergencyManager::DeactivateCorridor()
{
	if (!GetWorld())
	{
		return;
	}

	TArray<AActor*> Cars;

	UGameplayStatics::GetAllActorsOfClass(
		GetWorld(),
		ATrafficCar::StaticClass(),
		Cars
	);

	for (AActor* Actor : Cars)
	{
		ATrafficCar* Car = Cast<ATrafficCar>(Actor);

		if (!Car)
		{
			continue;
		}

		Car->SetEmergencyCorridorActive(false);
	}
}

void ATrafficEmergencyManager::StartFixingIncident()
{
	if (!BrokenCar || !EmergencyVehicle || !GetWorld())
	{
		return;
	}

	if (BrokenCar->EmergencyState == ETrafficEmergencyState::BeingFixed)
	{
		return;
	}

	BrokenCar->EmergencyState = ETrafficEmergencyState::BeingFixed;
	EmergencyVehicle->EmergencyState = ETrafficEmergencyState::BeingFixed;

	GetWorld()->GetTimerManager().SetTimer(
		ResolveEmergencyTimerHandle,
		this,
		&ATrafficEmergencyManager::ResolveIncident,
		FixDurationSec,
		false
	);
}

void ATrafficEmergencyManager::ResolveIncident()
{
	if (GetWorld())
	{
		if (UGameInstance* GI = GetWorld()->GetGameInstance())
		{
			if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
			{
				if (BrokenCar)
				{
					Net->UnregisterObstacle(BrokenCar);
				}
			}
		}
	}

	if (BrokenCar)
	{
		if (UGameInstance* GI = GetWorld()->GetGameInstance())
		{
			if (UTrafficMetricsSubsystem* Metrics =
				GI->GetSubsystem<UTrafficMetricsSubsystem>())
			{
				Metrics->MarkObjectCleared(BrokenCar);
			}
		}

		BrokenCar->EmergencyState = ETrafficEmergencyState::Resolved;

		if (PoolManagerRef)
		{
			PoolManagerRef->ReturnCarToPool(BrokenCar);
		}
	}

	if (EmergencyVehicle)
	{
		EmergencyVehicle->bIsEmergencyVehicle = false;
		EmergencyVehicle->bEmergencyCorridorActive = false;
		EmergencyVehicle->EmergencyState = ETrafficEmergencyState::Resolved;

		if (PoolManagerRef)
		{
			PoolManagerRef->ReturnCarToPool(EmergencyVehicle);
		}
	}

	DeactivateCorridor();

	BrokenCar = nullptr;
	EmergencyVehicle = nullptr;
	IncidentLane = nullptr;
	IncidentS = -1.f;
	bEmergencyActive = false;
}