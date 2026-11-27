#include "Components/MassDoorSpawnGenerator.h"
#include "MassSpawnLocationProcessor.h"

TArray<FTransform> UMassDoorSpawnGenerator::DoorTransforms = TArray<FTransform>();

void UMassDoorSpawnGenerator::Generate(UObject& QueryOwner, TConstArrayView<FMassSpawnedEntityType> EntityTypes, int32 Count, FFinishedGeneratingSpawnDataSignature& FinishedGeneratingSpawnDataDelegate) const
{
	if (DoorTransforms.Num() == 0)
	{
		FinishedGeneratingSpawnDataDelegate.ExecuteIfBound(TArray<FMassEntitySpawnDataGeneratorResult>());
		return;
	}

	TArray<FMassEntitySpawnDataGeneratorResult> ResultsArray;
	ResultsArray.SetNum(EntityTypes.Num());

	for (int32 TypeIndex = 0; TypeIndex < EntityTypes.Num(); ++TypeIndex)
	{
		FMassEntitySpawnDataGeneratorResult& Result = ResultsArray[TypeIndex];
		Result.SpawnDataProcessor = UMassSpawnLocationProcessor::StaticClass();
		
		Result.NumEntities = DoorTransforms.Num();
		Result.EntityConfigIndex = TypeIndex;

		FMassTransformsSpawnData TransformsData;
		TransformsData.Transforms = DoorTransforms;
		Result.SpawnData.InitializeAs<FMassTransformsSpawnData>(TransformsData);
	}

	FinishedGeneratingSpawnDataDelegate.ExecuteIfBound(ResultsArray);
}

void UMassDoorSpawnGenerator::SetDoorPositions(UObject* WorldContextObject, TArray<FTransform> Positions)
{
	DoorTransforms = Positions;
}