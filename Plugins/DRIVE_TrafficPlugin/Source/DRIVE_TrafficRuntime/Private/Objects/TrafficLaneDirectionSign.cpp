#include "Objects/TrafficLaneDirectionSign.h"

#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"

ATrafficLaneDirectionSign::ATrafficLaneDirectionSign()
{
	PrimaryActorTick.bCanEverTick = false;
}

void ATrafficLaneDirectionSign::BeginPlay()
{
	Super::BeginPlay();

	if (bAutoBindToNearestLane)
	{
		RebindToNearestLane();
	}

	RegisterLaneDirection();
}

bool ATrafficLaneDirectionSign::IsLaneOpen() const
{
	// Flecha verde: puede pasar.
	// Aspa roja / dirección contraria: no puede pasar.
	return Active && !OppositeDirection;
}

bool ATrafficLaneDirectionSign::RebindToNearestLane()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	TArray<AActor*> Roads;
	UGameplayStatics::GetAllActorsOfClass(
		World,
		ASplineRoad::StaticClass(),
		Roads
	);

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

		const FVector ClosestLocation =
			Road->Spline->FindLocationClosestToWorldLocation(
				MyLocation,
				ESplineCoordinateSpace::World
			);

		const float DistSq =
			FVector::DistSquared(MyLocation, ClosestLocation);

		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			BestRoad = Road;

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
	SignS = BestS;

	if (bDebugDirectionSign)
	{
		const FColor DebugColor = IsLaneOpen()
			? FColor::Green
			: FColor::Red;

		DrawDebugSphere(
			World,
			GetActorLocation(),
			90.f,
			16,
			DebugColor,
			false,
			5.f
		);

		UE_LOG(LogTemp, Warning,
			TEXT("[LaneDirectionSign] %s -> Lane=%s | S=%.1f | Active=%d | OppositeDirection=%d | LaneOpen=%d"),
			*GetName(),
			*GetNameSafe(AffectedLane),
			SignS,
			Active ? 1 : 0,
			OppositeDirection ? 1 : 0,
			IsLaneOpen() ? 1 : 0
		);
	}

	return true;
}

void ATrafficLaneDirectionSign::RegisterLaneDirection()
{
	if (!Active || !AffectedLane)
	{
		return;
	}

	const bool bLaneOpen = IsLaneOpen();

	AffectedLane->RegisterLaneClosurePoint(SignS, bLaneOpen);

	if (bDebugDirectionSign)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[LaneDirectionSign] Registered | Sign=%s | Lane=%s | S=%.1f | State=%s"),
			*GetName(),
			*GetNameSafe(AffectedLane),
			SignS,
			bLaneOpen ? TEXT("OPEN") : TEXT("CLOSED")
		);
	}
}