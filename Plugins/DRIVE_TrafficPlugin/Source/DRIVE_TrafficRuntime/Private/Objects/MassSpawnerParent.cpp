#include "Objects/MassSpawnerParent.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneGraphQuery.h"

void AMassSpawnerParent::BeginPlay()
{
	Super::BeginPlay();
}

bool AMassSpawnerParent::IsActorOnZoneGraph(FVector ActorLocation, float MaxDistance)
{
	UZoneGraphSubsystem* ZoneGraphSubsystem = GetWorld()->GetSubsystem<UZoneGraphSubsystem>();
	if (!ZoneGraphSubsystem)
		return false;

	float DistanceSq = 0.0f;
	FZoneGraphLaneLocation OutLocation;
	FBox SearchBox(ActorLocation - FVector(MaxDistance), ActorLocation + FVector(MaxDistance));

	// get closest lane
	FZoneGraphTagFilter TagFilter;
	bool bFoundLane = ZoneGraphSubsystem->FindNearestLane(SearchBox, TagFilter, OutLocation, DistanceSq);

	if (bFoundLane)
	{
		// check if actor is not before or after de zone graph
		FVector PointToActor = ActorLocation - OutLocation.Position;
		float LongitudinalDistance = FVector::DotProduct(PointToActor, OutLocation.Direction.GetSafeNormal());

		if (FMath::Abs(LongitudinalDistance) > 30.f)
			return false;

		// now check to the sides of the actor
		FVector LaneRight = FVector::CrossProduct(OutLocation.Direction, FVector::UpVector).GetSafeNormal();
		float LateralDistance = FVector::DotProduct(PointToActor, OutLocation.Tangent);

		if (FMath::Abs(LateralDistance) <= MaxDistance)
			return true;
	}

	return false;
}