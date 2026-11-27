#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/TrafficMetricsSubsystem.h"
#include "TrafficRoadObstacle.generated.h"

class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficRoadObstacle : public AActor
{
	GENERATED_BODY()

public:
	ATrafficRoadObstacle();

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

public:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacle")
	USceneComponent* SceneRoot;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	ASplineRoad* AffectedLane = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacle")
	float ObstacleS = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	float BlockRadiusCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	float StopBeforeObstacleCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	bool bBlocksLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	bool bAutoBindToNearestLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	bool bDebugObstacle = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|Obstacle")
	void RegisterObstacle();

	UFUNCTION(BlueprintCallable, Category="Traffic|Obstacle")
	void UnregisterObstacle();

	UFUNCTION(BlueprintCallable, Category="Traffic|Obstacle")
	bool RebindToNearestLane();

	UFUNCTION(BlueprintPure, Category="Traffic|Obstacle")
	float GetObstacleS() const { return ObstacleS; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Incident", meta=(ExposeOnSpawn="true"))
	ETrafficIncidentType IncidentType = ETrafficIncidentType::RoadObject;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Incident", meta=(ExposeOnSpawn="true"))
	bool bDetectedImmediately = false;
};