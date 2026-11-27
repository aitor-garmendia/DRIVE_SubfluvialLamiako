#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficEmergencyManager.generated.h"

class ATrafficCar;
class ATrafficPoolManager;
class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficEmergencyManager : public AActor
{
	GENERATED_BODY()

public:
	ATrafficEmergencyManager();

	virtual void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	ATrafficPoolManager* PoolManagerRef = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	TSubclassOf<ATrafficCar> EmergencyVehicleClass;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencySpawnDelaySec = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencySpawnBackDistanceCm = 7000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float ArrivalDistanceCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float FixDurationSec = 6.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float CorridorInfluenceDistanceCm = 9000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	bool bEmergencyActive = false;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Emergency")
	ATrafficCar* BrokenCar = nullptr;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Emergency")
	ATrafficCar* EmergencyVehicle = nullptr;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Emergency")
	ASplineRoad* IncidentLane = nullptr;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Emergency")
	float IncidentS = -1.f;

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void ReportIncident(ATrafficCar* InBrokenCar);

private:
	FTimerHandle SpawnEmergencyTimerHandle;
	FTimerHandle ResolveEmergencyTimerHandle;

	void SpawnEmergencyVehicle();
	void StartFixingIncident();
	void ResolveIncident();

	void ActivateCorridor();
	void DeactivateCorridor();

	FTransform BuildEmergencySpawnTransform() const;
};