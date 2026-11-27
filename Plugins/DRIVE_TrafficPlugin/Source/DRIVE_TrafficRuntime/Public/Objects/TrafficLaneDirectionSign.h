#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficLaneDirectionSign.generated.h"

class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficLaneDirectionSign : public AActor
{
	GENERATED_BODY()

public:
	ATrafficLaneDirectionSign();

protected:
	virtual void BeginPlay() override;

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	bool Active = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	bool OppositeDirection = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	int32 Tunel = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	int32 Carril = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	ASplineRoad* AffectedLane = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|LaneDirection")
	float SignS = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	bool bAutoBindToNearestLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneDirection")
	bool bDebugDirectionSign = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|LaneDirection")
	bool RebindToNearestLane();

	UFUNCTION(BlueprintCallable, Category="Traffic|LaneDirection")
	void RegisterLaneDirection();

	UFUNCTION(BlueprintPure, Category="Traffic|LaneDirection")
	bool IsLaneOpen() const;
};