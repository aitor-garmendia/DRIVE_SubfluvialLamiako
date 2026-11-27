// Fill out your copyright notice in the Description page of Project Settings.
#include "Components/TrafficUserComponent.h"
#include "Subsystems/RoadNetworkSubsystem.h"

// Sets default values for this component's properties
UTrafficUserComponent::UTrafficUserComponent()
{
	PrimaryComponentTick.bCanEverTick = true;

	WorldPos = FVector::ZeroVector;
	WorldVel = FVector::ZeroVector;
	bHasValidKinematicState = false;
}

void UTrafficUserComponent::BeginPlay()
{
	Super::BeginPlay();

	if (AActor* Owner = GetOwner())
	{
		WorldPos = Owner->GetActorLocation();
		WorldVel = FVector::ZeroVector;
		bHasValidKinematicState = true;
	}
	else
	{
		WorldPos = FVector::ZeroVector;
		WorldVel = FVector::ZeroVector;
		bHasValidKinematicState = false;
	}

	if (UWorld* World = GetWorld())
	if (auto* GI = World->GetGameInstance())
	if (auto* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
	{
		Net->RegisterPlayer(this);
		bRegisteredInNetwork = true;
	}
}

void UTrafficUserComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	AActor* Owner = GetOwner();
	if (!Owner)
	{
		return;
	}

	const FVector NewPos = Owner->GetActorLocation();

	if (!bHasValidKinematicState)
	{
		WorldPos = NewPos;
		WorldVel = FVector::ZeroVector;
		bHasValidKinematicState = true;
		return;
	}

	const float SafeDeltaTime = FMath::Max(DeltaTime, 1e-3f);
	const FVector InstantVel = (NewPos - WorldPos) / SafeDeltaTime;

	WorldVel = FMath::Lerp(WorldVel, InstantVel, 0.2f);
	WorldPos = NewPos;
}