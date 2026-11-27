#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ZoneGraphTypes.h"
#include "MassSpawnerParent.generated.h"

class UZoneGraphSubsystem;

UCLASS(Abstract, Blueprintable, BlueprintType)
class DRIVE_TRAFFICRUNTIME_API AMassSpawnerParent : public AActor
{
	GENERATED_BODY()

protected:
	virtual void BeginPlay() override;

public:
	UFUNCTION(BlueprintPure, Category = "Mass | Spawner")
	bool IsActorOnZoneGraph(FVector ActorLocation, float MaxDistance = 300.0f);
};