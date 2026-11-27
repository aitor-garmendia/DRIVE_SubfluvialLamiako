#include "Objects/TrafficRoadObstacle.h"

#include "Objects/SplineRoad.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Components/SplineComponent.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"

ATrafficRoadObstacle::ATrafficRoadObstacle()
{
	PrimaryActorTick.bCanEverTick = false;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);
}

void ATrafficRoadObstacle::BeginPlay()
{
	Super::BeginPlay();

	if (bAutoBindToNearestLane)
	{
		RebindToNearestLane();
	}

	RegisterObstacle();
}

void ATrafficRoadObstacle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	UnregisterObstacle();
	Super::EndPlay(EndPlayReason);
}

bool ATrafficRoadObstacle::RebindToNearestLane()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	TArray<AActor*> Roads;
	UGameplayStatics::GetAllActorsOfClass(World, ASplineRoad::StaticClass(), Roads);

	ASplineRoad* BestRoad = nullptr;
	float BestDistSq = TNumericLimits<float>::Max();
	float BestS = 0.f;
	FVector BestLocation = GetActorLocation();

	const FVector MyLocation = GetActorLocation();

	for (AActor* Actor : Roads)
	{
		ASplineRoad* Road = Cast<ASplineRoad>(Actor);
		if (!Road || !Road->Spline)
		{
			continue;
		}

		const FVector Closest =
			Road->Spline->FindLocationClosestToWorldLocation(
				MyLocation,
				ESplineCoordinateSpace::World
			);

		const float DistSq = FVector::DistSquared(MyLocation, Closest);

		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			BestRoad = Road;
			BestLocation = Closest;

			const float Key =
				Road->Spline->FindInputKeyClosestToWorldLocation(
					MyLocation
				);

			BestS =
				Road->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
		}
	}

	if (!BestRoad)
	{
		return false;
	}

	AffectedLane = BestRoad;
	ObstacleS = BestS;

	SetActorLocation(BestLocation + FVector(0.f, 0.f, 25.f));

	if (bDebugObstacle && GetWorld())
	{
		DrawDebugSphere(
			GetWorld(),
			GetActorLocation(),
			80.f,
			16,
			FColor::Orange,
			false,
			3.f
		);

		UE_LOG(LogTemp, Warning,
			TEXT("[TrafficObstacle] %s bound to lane %s at S=%.1f"),
			*GetName(),
			*GetNameSafe(AffectedLane),
			ObstacleS
		);
	}

	return true;
}

void ATrafficRoadObstacle::RegisterObstacle()
{
	if (!bBlocksLane || !AffectedLane || !GetWorld())
	{
		return;
	}

	if (UGameInstance* GI = GetWorld()->GetGameInstance())
	{
		if (UTrafficMetricsSubsystem* Metrics =
			GI->GetSubsystem<UTrafficMetricsSubsystem>())
		{
			Metrics->StartIncident(this, IncidentType, AffectedLane, ObstacleS, bDetectedImmediately);
		}

		if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
		{
			Net->RegisterObstacle(this, AffectedLane, ObstacleS, BlockRadiusCm, StopBeforeObstacleCm);
		}
	}
}

void ATrafficRoadObstacle::UnregisterObstacle()
{
	if (!GetWorld())
	{
		return;
	}

	if (UGameInstance* GI = GetWorld()->GetGameInstance())
	{
		if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
		{
			Net->UnregisterObstacle(this);
		}
	}
}