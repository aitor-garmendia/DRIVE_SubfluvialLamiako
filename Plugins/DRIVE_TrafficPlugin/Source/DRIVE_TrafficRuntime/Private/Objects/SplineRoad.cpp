#include "Objects/SplineRoad.h"
#include "Subsystems/RoadNetworkSubsystem.h"

// Sets default values
ASplineRoad::ASplineRoad()
{
	// No hace nada en el Tick: eran 269 ticks vacios por fotograma en el Subfluvial.
	PrimaryActorTick.bCanEverTick = false;

	Spline = CreateDefaultSubobject<USplineComponent>(TEXT("Spline"));
	RootComponent = Spline;

	VehicleList = CreateDefaultSubobject<UVehicleListComponent>(TEXT("VehileListComponent"));
}

void ASplineRoad::BeginPlay()
{
	Super::BeginPlay();

	if (UWorld* World = GetWorld())
	if (auto* GI = World->GetGameInstance())
	if (auto* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
	{
		Net->RegisterLane(this, LeftParallel, RightParallel, NextRoads);
		bRegisteredInNetwork = true;
	}
}

void ASplineRoad::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
}

void ASplineRoad::SetLaneSpeedLimitKmh(float NewSpeedLimitKmh)
{
	LaneSpeedLimitKmh = FMath::Max(0.f, NewSpeedLimitKmh);
	bOverrideSpeedLimit = true;
}

void ASplineRoad::RegisterSpeedLimitPoint(float DistanceCm, float NewSpeedLimitKmh)
{
    if (!Spline)
    {
        return;
    }

    const float LaneLength = Spline->GetSplineLength();

    FTrafficSpeedLimitPoint NewPoint;
    NewPoint.DistanceCm = FMath::Clamp(DistanceCm, 0.f, LaneLength);
    NewPoint.SpeedLimitKmh = FMath::Clamp(NewSpeedLimitKmh, 0.f, 200.f);

    SpeedLimitPoints.Add(NewPoint);

    SpeedLimitPoints.Sort([](
        const FTrafficSpeedLimitPoint& A,
        const FTrafficSpeedLimitPoint& B)
    {
        return A.DistanceCm < B.DistanceCm;
    });

    bUseSpeedLimitPoints = true;
}

float ASplineRoad::GetSpeedLimitAtDistance(float DistanceCm) const
{
    if (!bOverrideSpeedLimit)
    {
        return LaneSpeedLimitKmh;
    }

    if (!bUseSpeedLimitPoints || SpeedLimitPoints.Num() == 0)
    {
        return LaneSpeedLimitKmh;
    }

    float Result = LaneSpeedLimitKmh;

    for (const FTrafficSpeedLimitPoint& Point : SpeedLimitPoints)
    {
        if (DistanceCm >= Point.DistanceCm)
        {
            Result = Point.SpeedLimitKmh;
        }
        else
        {
            break;
        }
    }

    return Result;
}

bool ASplineRoad::GetUpcomingLowerSpeedLimit(
    float CurrentS,
    float LookAheadCm,
    float& OutDistanceToChangeCm,
    float& OutNewSpeedLimitKmh) const
{
    OutDistanceToChangeCm = BIG_NUMBER;
    OutNewSpeedLimitKmh = LaneSpeedLimitKmh;

    if (!bUseSpeedLimitPoints || SpeedLimitPoints.Num() == 0)
    {
        return false;
    }

    const float CurrentLimit = GetSpeedLimitAtDistance(CurrentS);

    for (const FTrafficSpeedLimitPoint& Point : SpeedLimitPoints)
    {
        if (Point.DistanceCm <= CurrentS)
        {
            continue;
        }

        const float DistanceToPoint = Point.DistanceCm - CurrentS;

        if (DistanceToPoint > LookAheadCm)
        {
            continue;
        }

        if (Point.SpeedLimitKmh < CurrentLimit)
        {
            OutDistanceToChangeCm = DistanceToPoint;
            OutNewSpeedLimitKmh = Point.SpeedLimitKmh;
            return true;
        }
    }

    return false;
}

void ASplineRoad::RegisterLaneClosurePoint(float DistanceCm, bool bLaneOpen)
{
    if (!Spline)
    {
        return;
    }

    const float LaneLength = Spline->GetSplineLength();

    FTrafficLaneClosurePoint NewPoint;
    NewPoint.DistanceCm = FMath::Clamp(DistanceCm, 0.f, LaneLength);
    NewPoint.bLaneOpen = bLaneOpen;

    LaneClosurePoints.Add(NewPoint);

    LaneClosurePoints.Sort([](
        const FTrafficLaneClosurePoint& A,
        const FTrafficLaneClosurePoint& B)
    {
        return A.DistanceCm < B.DistanceCm;
    });

    bUseLaneClosurePoints = true;
}

bool ASplineRoad::IsLaneOpenAtDistance(float DistanceCm) const
{
    if (!bUseLaneClosurePoints || LaneClosurePoints.Num() == 0)
    {
        return true;
    }

    bool bCurrentOpen = true;

    for (const FTrafficLaneClosurePoint& Point : LaneClosurePoints)
    {
        if (DistanceCm >= Point.DistanceCm)
        {
            bCurrentOpen = Point.bLaneOpen;
        }
        else
        {
            break;
        }
    }

    return bCurrentOpen;
}

bool ASplineRoad::GetNearestClosureAhead(
    float CurrentS,
    float LookAheadCm,
    float& OutDistanceToClosureCm,
    float& OutClosureS) const
{
    OutDistanceToClosureCm = BIG_NUMBER;
    OutClosureS = -1.f;

    if (!bUseLaneClosurePoints || LaneClosurePoints.Num() == 0)
    {
        return false;
    }

    const bool bCurrentlyOpen = IsLaneOpenAtDistance(CurrentS);

    for (const FTrafficLaneClosurePoint& Point : LaneClosurePoints)
    {
        if (Point.DistanceCm <= CurrentS)
        {
            continue;
        }

        const float Dist = Point.DistanceCm - CurrentS;

        if (Dist > LookAheadCm)
        {
            continue;
        }

        if (bCurrentlyOpen && !Point.bLaneOpen)
        {
            OutDistanceToClosureCm = Dist;
            OutClosureS = Point.DistanceCm;
            return true;
        }
    }

    return false;
}
bool ASplineRoad::IsTunnelBetween(float S0, float S1) const
{
	for (const FVector2D& R : TunnelRangesS)
	{
		if (R.X <= S1 && R.Y >= S0)
		{
			return true;
		}
	}
	return false;
}

void ASplineRoad::AddTunnelRange(float S0, float S1)
{
	FVector2D N(FMath::Min(S0, S1), FMath::Max(S0, S1));
	for (int32 i = TunnelRangesS.Num() - 1; i >= 0; --i)
	{
		const FVector2D R = TunnelRangesS[i];
		if (R.X <= N.Y + 1.f && R.Y >= N.X - 1.f)
		{
			N.X = FMath::Min(N.X, R.X);
			N.Y = FMath::Max(N.Y, R.Y);
			TunnelRangesS.RemoveAt(i);
		}
	}
	TunnelRangesS.Add(N);
}
