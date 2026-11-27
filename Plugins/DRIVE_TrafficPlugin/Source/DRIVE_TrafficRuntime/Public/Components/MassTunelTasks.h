#pragma once

#include "CoreMinimal.h"
#include "StateTreeTypes.h"
#include "MassStateTreeTypes.h"
#include "MassZoneGraphNavigationFragments.h"
#include "MassNavigationFragments.h"
#include "MassCommonFragments.h"
#include "MassMovementFragments.h"
#include "StateTreeInstanceData.h"
#include "ZoneGraphTypes.h"
#include "Tasks/MassZoneGraphPathFollowTask.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "MassTunelTasks.generated.h"

////////////////////////////////////////////////////////////////////
// TUNEL UTILS
////////////////////////////////////////////////////////////////////
UCLASS()
class DRIVE_TRAFFICRUNTIME_API UMassTunelUtils : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	static AActor* GetClosestExit(const UWorld* World, const UZoneGraphSubsystem* Subsystem, const FVector AgentPos, const FString& Tag);
	static bool ClosestLane(const UZoneGraphSubsystem* Subsystem, const FVector& Center, float Extent, FZoneGraphLaneLocation& OutLocation);
};

////////////////////////////////////////////////////////////////////
// BUSCAR SALIDA MÁS CERCANA (ZONE GRAPH)
////////////////////////////////////////////////////////////////////
USTRUCT()
struct FBuscarSalidaCercanaInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Output")
	FMassZoneGraphTargetLocation OutputTargetLocation;
};

USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FBuscarSalidaCercana : public FMassStateTreeTaskBase
{
	GENERATED_BODY()

public:
	FBuscarSalidaCercana() = default;
	using FInstanceDataType = FBuscarSalidaCercanaInstanceData;

    virtual bool Link(FStateTreeLinker& Linker) override;
	virtual const UScriptStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;

protected:
	TStateTreeExternalDataHandle<FTransformFragment> TransformHandle;
	TStateTreeExternalDataHandle<FMassZoneGraphLaneLocationFragment> LaneLocationHandle;
};

////////////////////////////////////////////////////////////////////
// POSICIÓN SALIDA (NAV MESH)
////////////////////////////////////////////////////////////////////
USTRUCT()
struct FPosicionSalidaInstanceData
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Output")
	FMassTargetLocation OutputNavMeshTarget;
};

USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FPosicionSalida : public FMassStateTreeTaskBase
{
	GENERATED_BODY()

public:
	FPosicionSalida() = default;
	using FInstanceDataType = FPosicionSalidaInstanceData;

	virtual bool Link(FStateTreeLinker& Linker) override;
	virtual const UScriptStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;

protected:
	TStateTreeExternalDataHandle<FTransformFragment> TransformHandle;
	TStateTreeExternalDataHandle<FMassZoneGraphLaneLocationFragment> LaneLocationHandle;
};

////////////////////////////////////////////////////////////////////
// MASS DELAY TASK
////////////////////////////////////////////////////////////////////
USTRUCT()
struct FMassDelayTaskInstanceData
{
	GENERATED_BODY()

	UPROPERTY()
	float TimeLeft = 0.0f;
};

USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FMassDelayTask : public FMassStateTreeTaskBase
{
	GENERATED_BODY()

public:
	FMassDelayTask() = default;
	using FInstanceDataType = FMassDelayTaskInstanceData;

	virtual const UScriptStruct* GetInstanceDataType() const override { return FInstanceDataType::StaticStruct(); }
	
	virtual EStateTreeRunStatus EnterState(FStateTreeExecutionContext& Context, const FStateTreeTransitionResult& Transition) const override;
	virtual EStateTreeRunStatus Tick(FStateTreeExecutionContext& Context, const float DeltaTime) const override;

	UPROPERTY(EditAnywhere, Category = "Settings")
	float MinDuration = 0.0f;

	UPROPERTY(EditAnywhere, Category = "Settings")
	float MaxDuration = 10.0f;
};