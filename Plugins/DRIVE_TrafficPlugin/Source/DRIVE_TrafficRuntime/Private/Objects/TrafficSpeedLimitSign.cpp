#include "Objects/TrafficSpeedLimitSign.h"

#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"

ATrafficSpeedLimitSign::ATrafficSpeedLimitSign()
{
    PrimaryActorTick.bCanEverTick = false;
}

void ATrafficSpeedLimitSign::BeginPlay()
{
    Super::BeginPlay();

    if (bAutoBindToNearestLane)
    {
        RebindToNearestLane();
    }

    RegisterSpeedLimit();
}

bool ATrafficSpeedLimitSign::RebindToNearestLane()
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

    const FVector MyLocation = GetActorLocation();

    for (AActor* Actor : Roads)
    {
        ASplineRoad* Road = Cast<ASplineRoad>(Actor);
        if (!Road || !Road->Spline)
        {
            continue;
        }

        const FVector ClosestLocation = Road->Spline->FindLocationClosestToWorldLocation(MyLocation, ESplineCoordinateSpace::World);
        const float DistSq = FVector::DistSquared(MyLocation, ClosestLocation);

        if (DistSq < BestDistSq)
        {
            BestDistSq = DistSq;
            BestRoad = Road;

            const float Key = Road->Spline->FindInputKeyClosestToWorldLocation(MyLocation);
            BestS = Road->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
        }
    }

    if (!BestRoad)
    {
        return false;
    }

    AffectedLane = BestRoad;
    SignS = BestS;

    if (bDebugSpeedSign)
    {
        UE_LOG(LogTemp, Warning,
            TEXT("[SpeedSign] %s -> Lane=%s | S=%.1f | Velocity=%d"),
            *GetName(),
            *GetNameSafe(AffectedLane),
            SignS,
            Velocity
        );

        DrawDebugSphere(World, GetActorLocation(), 80.f, 12, FColor::Cyan, false, 5.f);
    }

    return true;
}

void ATrafficSpeedLimitSign::RegisterSpeedLimit()
{
    if (!Active || !AffectedLane)
    {
        return;
    }

    AffectedLane->RegisterSpeedLimitPoint(SignS, static_cast<float>(Velocity));
}