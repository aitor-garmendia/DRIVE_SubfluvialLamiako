#include "Components/MassTunelTasks.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/TargetPoint.h"
#include "ZoneGraphSubsystem.h"
#include "ZoneGraphQuery.h"
#include "StateTreeLinker.h"
#include "StateTreeExecutionContext.h"
#include "MassStateTreeExecutionContext.h"
#include "MassEntitySubsystem.h"       
#include "NavigationSystem.h"
#include "Components/BoxComponent.h"
#include "MassMovementFragments.h"
#include "GameFramework/Actor.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimInstance.h"

////////////////////////////////////////////////////////////////////
// TUNEL UTILS
////////////////////////////////////////////////////////////////////
AActor* UMassTunelUtils::GetClosestExit(const UWorld* World, const UZoneGraphSubsystem* Subsystem, const FVector AgentPos, const FString& Tag)
{
	if (!World)
        return nullptr;

	// get all exit points
	TArray<AActor*> AllExits;
	UGameplayStatics::GetAllActorsWithTag(World, FName(Tag), AllExits);

	// get all dangers in the tunnel
	TArray<AActor*> Dangers;
	UGameplayStatics::GetAllActorsWithTag(World, FName(TEXT("Peligro")), Dangers);

	float MinDistance = MAX_FLT;
	AActor* ClosestExit = nullptr;

	// get agent´s closest lane
	FZoneGraphLaneLocation AgentLane;
	if (!UMassTunelUtils::ClosestLane(Subsystem, AgentPos, 500.f, AgentLane))
        return nullptr;

	for (AActor* Exit : AllExits)
	{
		// get distance to exit
		FVector ExitPos = Exit->GetActorLocation();
		float DistToExit = FVector::DistSquared(AgentPos, ExitPos);		

		// project exit in agent´s lane
		float ExitDistSq = 0.0f;
		FZoneGraphLaneLocation ExitLaneProjected;
		if (!Subsystem->FindNearestLocationOnLane(AgentLane.LaneHandle, ExitPos, 3000.f, ExitLaneProjected, ExitDistSq))
        	continue;

		// check dangers in the way
		for (AActor* Danger : Dangers)
		{
			// if exit is closer than danger there is no problem
			FVector DangerPos = Danger->GetActorLocation();
			float DistToDanger = FVector::DistSquared(AgentPos, DangerPos);
			if (DistToDanger > DistToExit)
				continue;

			// check if danger is in agent´s tunnel
			FZoneGraphLaneLocation DangerLane;
			if (UMassTunelUtils::ClosestLane(Subsystem, DangerPos, 500.f, DangerLane))
				if (DangerLane.LaneHandle.DataHandle != AgentLane.LaneHandle.DataHandle)
					continue;		

			// check if danger is in the exit´s way
			FZoneGraphLaneLocation DangerLaneProjected;
			if (Subsystem->FindNearestLocationOnLane(AgentLane.LaneHandle, DangerPos, 1500.f, DangerLaneProjected, ExitDistSq))
			{
				float MinBound = FMath::Min(AgentLane.DistanceAlongLane, ExitLaneProjected.DistanceAlongLane);
				float MaxBound = FMath::Max(AgentLane.DistanceAlongLane, ExitLaneProjected.DistanceAlongLane);

				// check if danger is between agent and exit
				if (DangerLaneProjected.DistanceAlongLane >= MinBound && DangerLaneProjected.DistanceAlongLane <= MaxBound)
				{
					DistToExit = MAX_FLT; // not valid exit
					break;
				}
			}
		}

		if (DistToExit < MinDistance)
		{
			MinDistance = DistToExit;
			ClosestExit = Exit;
		}
	}

	return ClosestExit;
}

bool UMassTunelUtils::ClosestLane(const UZoneGraphSubsystem* Subsystem, const FVector& Center, float Extent, FZoneGraphLaneLocation& OutLocation)
{
	if (!Subsystem)
		return false;

    // get lanes in given position area
    float DistanceSq = 0.0f;
	FZoneGraphTagFilter TagFilter;
	const FVector SearchExtent(Extent);
    
	// return closest lane to position
	FBox SearchBox(Center - SearchExtent, Center + SearchExtent);
	return Subsystem->FindNearestLane(SearchBox, TagFilter, OutLocation, DistanceSq);
}

////////////////////////////////////////////////////////////////////
// BUSCAR SALIDA MÁS CERCANA (ZONE GRAPH)
////////////////////////////////////////////////////////////////////
bool FBuscarSalidaCercana::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(TransformHandle);
	Linker.LinkExternalData(LaneLocationHandle);
	return true;
}

EStateTreeRunStatus FBuscarSalidaCercana::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
    FInstanceDataType& InstanceData = Context.GetInstanceData<FInstanceDataType>(*this);
    const FTransformFragment& TransformFragment = Context.GetExternalData(TransformHandle);
	FMassZoneGraphLaneLocationFragment& LaneLocation = Context.GetExternalData(LaneLocationHandle);
    const FVector AgentPos = TransformFragment.GetTransform().GetLocation();

	UZoneGraphSubsystem* ZoneGraphSubsystem = Context.GetWorld()->GetSubsystem<UZoneGraphSubsystem>();
    if (!ZoneGraphSubsystem)
		return EStateTreeRunStatus::Failed;
	
    // get current agent closest lane
	FZoneGraphLaneLocation AgentLane;
    if (!UMassTunelUtils::ClosestLane(ZoneGraphSubsystem, AgentPos, 500.f, AgentLane))
        return EStateTreeRunStatus::Failed;

    // get closest exit
    AActor* ClosestExit = UMassTunelUtils::GetClosestExit(Context.GetWorld(), ZoneGraphSubsystem, AgentPos, "SalidaTunel");
    if (!ClosestExit)
        return EStateTreeRunStatus::Failed;

	// check if target is behind player
	bool reversed = false;
    FVector DirectionToExit = (ClosestExit->GetActorLocation() - AgentPos).GetSafeNormal();
    if (FVector::DotProduct(AgentLane.Direction, DirectionToExit) <= 0.f)
		reversed = true;

	// set agent´s lane to start following it
	LaneLocation.LaneHandle = AgentLane.LaneHandle;
	LaneLocation.DistanceAlongLane = AgentLane.DistanceAlongLane;

	// get exit´s closest point to agent´s lane
    float DistanceSq = 0.0f;
	FZoneGraphLaneLocation TargetLane;
    ZoneGraphSubsystem->FindNearestLocationOnLane(AgentLane.LaneHandle, ClosestExit->GetActorLocation(), 3000.f, TargetLane, DistanceSq);
	
    // target zone graph
    InstanceData.OutputTargetLocation.LaneHandle = AgentLane.LaneHandle;
    InstanceData.OutputTargetLocation.EndOfPathPosition = TargetLane.Position;
    InstanceData.OutputTargetLocation.EndOfPathIntent = EMassMovementAction::Move;
    InstanceData.OutputTargetLocation.TargetDistance = TargetLane.DistanceAlongLane;
    InstanceData.OutputTargetLocation.bMoveReverse = reversed;
    return EStateTreeRunStatus::Succeeded;
}

////////////////////////////////////////////////////////////////////
// POSICIÓN SALIDA (NAV MESH)
////////////////////////////////////////////////////////////////////
bool FPosicionSalida::Link(FStateTreeLinker& Linker)
{
	Linker.LinkExternalData(TransformHandle);
	Linker.LinkExternalData(LaneLocationHandle);
	return true;
}

EStateTreeRunStatus FPosicionSalida::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	// reset zone graph path info
	FMassZoneGraphLaneLocationFragment& LaneLocation = Context.GetExternalData(LaneLocationHandle);
	LaneLocation.LaneHandle.Reset();
	LaneLocation.DistanceAlongLane = 0.f;

	FInstanceDataType& InstanceData = Context.GetInstanceData<FInstanceDataType>(*this);
    const FTransformFragment& TransformFragment = Context.GetExternalData(TransformHandle);
    const FVector AgentPos = TransformFragment.GetTransform().GetLocation();

    // get closest exit
	UZoneGraphSubsystem* ZoneGraphSubsystem = Context.GetWorld()->GetSubsystem<UZoneGraphSubsystem>();
    AActor* ClosestExit = UMassTunelUtils::GetClosestExit(Context.GetWorld(), ZoneGraphSubsystem, AgentPos, "SalidaTunel");
    if (!ClosestExit)
		return EStateTreeRunStatus::Failed;

	UBoxComponent* Box = ClosestExit->FindComponentByClass<UBoxComponent>();
	if (!Box)
		return EStateTreeRunStatus::Failed;
    const FVector Extent = Box->GetScaledBoxExtent();
    FVector RandomOffset(FMath::FRandRange(-Extent.X, Extent.X), FMath::FRandRange(-Extent.Y, Extent.Y), 0.f);
	FVector FinalPosition = Box->GetComponentLocation() + Box->GetComponentQuat().RotateVector(RandomOffset);
	
	// project exit position to nav system
	UNavigationSystemV1* NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(Context.GetWorld());
	FNavLocation ProjectedLocation;
	NavSys->ProjectPointToNavigation(FinalPosition, ProjectedLocation);

    InstanceData.OutputNavMeshTarget.EndOfPathPosition = ProjectedLocation.Location;
    InstanceData.OutputNavMeshTarget.EndOfPathIntent = EMassMovementAction::Stand;

    return EStateTreeRunStatus::Running;
}

////////////////////////////////////////////////////////////////////
// MASS DELAY TASK
////////////////////////////////////////////////////////////////////
EStateTreeRunStatus FMassDelayTask::EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData<FInstanceDataType>(*this);
	InstanceData.TimeLeft = FMath::FRandRange(MinDuration, MaxDuration);
	return EStateTreeRunStatus::Running;
}

EStateTreeRunStatus FMassDelayTask::Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const
{
	FInstanceDataType& InstanceData = Context.GetInstanceData<FInstanceDataType>(*this);
	InstanceData.TimeLeft -= DeltaTime;

	if (InstanceData.TimeLeft <= 0.0f)
		return EStateTreeRunStatus::Succeeded;
	return EStateTreeRunStatus::Running;
}