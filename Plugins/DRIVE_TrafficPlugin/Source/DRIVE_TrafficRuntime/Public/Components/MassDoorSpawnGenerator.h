#pragma once

#include "CoreMinimal.h"
#include "MassEntitySpawnDataGeneratorBase.h"
#include "MassSpawnerTypes.h" 
#include "MassDoorSpawnGenerator.generated.h"

UCLASS(BlueprintType)
class DRIVE_TRAFFICRUNTIME_API UMassDoorSpawnGenerator : public UMassEntitySpawnDataGeneratorBase
{
	GENERATED_BODY()

public:
    virtual void Generate(UObject& QueryOwner, TConstArrayView<FMassSpawnedEntityType> EntityTypes, int32 Count, FFinishedGeneratingSpawnDataSignature& FinishedGeneratingSpawnDataDelegate) const override;
    
	UFUNCTION(BlueprintCallable, Category = "Mass | Spawn", meta = (WorldContext = "WorldContextObject"))
	static void SetDoorPositions(UObject* WorldContextObject, TArray<FTransform> Positions);

private:
	static TArray<FTransform> DoorTransforms;
};