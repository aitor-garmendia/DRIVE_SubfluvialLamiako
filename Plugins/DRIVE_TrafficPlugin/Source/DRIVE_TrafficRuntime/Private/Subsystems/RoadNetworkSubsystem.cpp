#include "Subsystems/RoadNetworkSubsystem.h"
#include "Objects/SplineRoad.h"
#include "Components/TrafficUserComponent.h"
#include "Subsystems/TrafficMetricsSubsystem.h"

void URoadNetworkSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
}

void URoadNetworkSubsystem::Deinitialize()
{
    Lanes.Empty();
    Adjacency.Empty();
    Player.Reset();
    Obstacles.Empty();
    Super::Deinitialize();
}

void URoadNetworkSubsystem::RegisterLane(ASplineRoad* Lane,
                                         ASplineRoad* LeftParallel,
                                         ASplineRoad* RightParallel,
                                         const TArray<ASplineRoad*>& NextRoads)
{
    if (!Lane) return;

    Lanes.AddUnique(Lane);

    FAdjacency& A = Adjacency.FindOrAdd(Lane);
    A.Left = LeftParallel;
    A.Right= RightParallel;
    A.Next.Reset();
    for(ASplineRoad* N : NextRoads)
    {
        if(IsValid(N)) { A.Next.AddUnique(N); }
    }
}

void URoadNetworkSubsystem::RegisterPlayer(UTrafficUserComponent* InPlayer)
{
    Player = InPlayer;
}

FVector URoadNetworkSubsystem::GetPlayerPosition() const
{
    return Player.IsValid() ? Player->WorldPos : FVector::ZeroVector;
}

FVector URoadNetworkSubsystem::GetPlayerVelocity() const
{
    return Player.IsValid() ? Player->WorldVel : FVector::ZeroVector;
}

const FAdjacency* URoadNetworkSubsystem::GetAdjacency(const ASplineRoad* Lane) const
{
    if(!Lane) return nullptr;  
    return Adjacency.Find(const_cast<ASplineRoad*>(Lane));
}

///Debug
void URoadNetworkSubsystem::Traffic_DumpNetwork() const
{
    for (auto& W : Lanes)
    {
        const ASplineRoad* L = W.Get();
        if (!L) continue;
        const FAdjacency* A = Adjacency.Find(const_cast<ASplineRoad*>(L));
        const int32 NextN = A ? A->Next.Num() : 0;
    }
}

void URoadNetworkSubsystem::DebugPrintSummary() const
{
    if (!GEngine) return;
    const FString Msg = FString::Printf(TEXT("Traffic: Lanes=%d  Player=%s"),
        Lanes.Num(),
        Player.IsValid() ? *Player->GetOwner()->GetName() : TEXT("None"));
    GEngine->AddOnScreenDebugMessage(-1, 3.f, FColor::Cyan, Msg);
}

void URoadNetworkSubsystem::RegisterObstacle(AActor* ObstacleActor, ASplineRoad* Lane, float S, float BlockRadiusCm, float StopBeforeObstacleCm)
{
	if (!IsValid(ObstacleActor) || !IsValid(Lane))
	{
		return;
	}

	//UnregisterObstacle(ObstacleActor);

	// Limpieza interna para evitar duplicados.
	Obstacles.RemoveAll([ObstacleActor](const FTrafficLaneObstacle& ExistingObstacle)
	{
		return !ExistingObstacle.ObstacleActor.IsValid() || ExistingObstacle.ObstacleActor.Get() == ObstacleActor;
	});

	FTrafficLaneObstacle NewObstacle;
	NewObstacle.ObstacleActor = ObstacleActor;
	NewObstacle.Lane = Lane;
	NewObstacle.S = S;
	NewObstacle.BlockRadiusCm = FMath::Max(50.f, BlockRadiusCm);
	NewObstacle.StopBeforeObstacleCm = FMath::Max(100.f, StopBeforeObstacleCm);
	NewObstacle.bActive = true;

	Obstacles.Add(NewObstacle);

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTrafficMetricsSubsystem* Metrics =
			GI->GetSubsystem<UTrafficMetricsSubsystem>())
		{
			Metrics->NotifyObstacleRegistered(ObstacleActor, Lane, S);
		}
	}
}

void URoadNetworkSubsystem::UnregisterObstacle(AActor* ObstacleActor)
{
	if (!ObstacleActor)
	{
		return;
	}

	if (UGameInstance* GI = GetGameInstance())
	{
		if (UTrafficMetricsSubsystem* Metrics =
			GI->GetSubsystem<UTrafficMetricsSubsystem>())
		{
			Metrics->NotifyObstacleUnregistered(ObstacleActor);
		}
	}

	Obstacles.RemoveAll([ObstacleActor](const FTrafficLaneObstacle& Obstacle)
	{
		return !Obstacle.ObstacleActor.IsValid()
			|| Obstacle.ObstacleActor.Get() == ObstacleActor;
	});
}

bool URoadNetworkSubsystem::GetNearestObstacleAhead(
	const ASplineRoad* Lane,
	float CurrentS,
	float LookAheadCm,
	FTrafficLaneObstacle& OutObstacle,
	float& OutDistanceToObstacleCm) const
{
	OutDistanceToObstacleCm = BIG_NUMBER;

	if (!Lane || LookAheadCm <= 0.f)
	{
		return false;
	}

	bool bFound = false;

	for (const FTrafficLaneObstacle& Obstacle : Obstacles)
	{
		if (!Obstacle.bActive)
		{
			continue;
		}

		if (!Obstacle.ObstacleActor.IsValid() || !Obstacle.Lane.IsValid())
		{
			continue;
		}

		if (Obstacle.Lane.Get() != Lane)
		{
			continue;
		}

		const float RawDeltaS = Obstacle.S - CurrentS;
        const float DeltaS = RawDeltaS - Obstacle.BlockRadiusCm;

		if (DeltaS <= 0.f)
		{
			continue;
		}

		if (DeltaS > LookAheadCm)
		{
			continue;
		}

		if (DeltaS < OutDistanceToObstacleCm)
		{
			OutObstacle = Obstacle;
			OutDistanceToObstacleCm = DeltaS;
			bFound = true;
		}
	}

	return bFound;
}