#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficSpawnArea.generated.h"

class UBoxComponent;
class ATrafficPoolManager;
class ATrafficCar;
class ASplineRoad;

USTRUCT(BlueprintType)
struct FTrafficSpawnVehicleOption
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	TSubclassOf<ATrafficCar> CarClass = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn", meta=(ClampMin="0"))
	int32 SpawnWeight = 1;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficSpawnArea : public AActor
{
	GENERATED_BODY()

public:
	ATrafficSpawnArea();

protected:
	virtual void BeginPlay() override;

public:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Spawn")
	USceneComponent* SceneRoot;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Spawn")
	UBoxComponent* SpawnBox;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	TArray<FTrafficSpawnVehicleOption> SpawnPool;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	ATrafficPoolManager* PoolManagerRef = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	bool bAutoFindPoolManager = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	bool bEnabled = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	float SpawnIntervalSuccess = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	float SpawnIntervalBlocked = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	bool bLogSpawnArea = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn")
	void StartSpawnLoop();

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn")
	void StopSpawnLoop();

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn")
	void TrySpawnVehicle();

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn")
	bool CanSpawnNow() const;

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn")
	int32 GetCarsInsideCount() const { return CarsInsideCount; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn")
	float SpawnReservationTime = 1.5f;

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn")
	TSubclassOf<ATrafficCar> ChooseVehicleClassByWeight() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn")
	void SetSpawnWeightForClass(TSubclassOf<ATrafficCar> CarClass, int32 NewWeight);

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn")
	void SetSpawnWeights(const TArray<TSubclassOf<ATrafficCar>>& CarClasses, const TArray<int32>& NewWeights);

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn")
	ASplineRoad* GetCachedSpawnRoad() const { return CachedSpawnRoad; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	bool bReduceSpawnOnForcedMergeLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	float ForcedMergeLaneSpawnMultiplier = 1.60f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	float ForcedMergeLaneExtraReservationSec = 0.60f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Congestion")
	bool bBlockWhenLaneCongested = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Congestion")
	float CongestionLookAheadCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Congestion")
	float MinSpawnFrontGapCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Congestion")
	int32 MaxCarsAheadInWindow = 3;

		UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	float SpawnSuccessJitterMin = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	float SpawnSuccessJitterMax = 1.25f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	float SpawnBlockedJitterMin = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	float SpawnBlockedJitterMax = 1.20f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	int32 ConsecutiveCongestionBlocks = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	float ExtraBlockedDelayPerCongestion = 0.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Timing")
	int32 MaxCongestionPenaltySteps = 6;

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn|Density")
	void SetTrafficDensity(float NormalizedDensity);

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn|Density")
	float GetTrafficDensity() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Density", meta=(ClampMin="0.1", ClampMax="20.0"))
	float MinSpawnIntervalForMaxDensity = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Density", meta=(ClampMin="0.1", ClampMax="60.0"))
	float MaxSpawnIntervalForMinDensity = 12.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Density", meta=(ClampMin="0.0", ClampMax="1.0"))
	float CurrentDensity = 0.5f;

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn|Density")
	void SetTrafficDensityPercent(float DensityPercent);

	UFUNCTION(BlueprintCallable, Category="Traffic|Spawn|Intensity")
	void ApplyTrafficIntensity(float VehiclesPerHour, float HeavyVehiclesPerHour);

	UFUNCTION(BlueprintPure, Category="Traffic|Spawn|Density")
	float GetTrafficDensityPercent() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Density")
	float CurrentDensityPercent = 50.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|LaneRules")
	bool bBlockHeavyVehiclesOnLeftLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|LaneRules")
	bool bLogBlockedVehicleTypeByLane = false;

protected:
	UFUNCTION()
	void OnSpawnBoxBeginOverlap(
		UPrimitiveComponent* OverlappedComp,
		AActor* OtherActor,
		UPrimitiveComponent* OtherComp,
		int32 OtherBodyIndex,
		bool bFromSweep,
		const FHitResult& SweepResult
	);

	UFUNCTION()
	void OnSpawnBoxEndOverlap(
		UPrimitiveComponent* OverlappedComp,
		AActor* OtherActor,
		UPrimitiveComponent* OtherComp,
		int32 OtherBodyIndex
	);

private:
	UPROPERTY()
	TSet<TObjectPtr<ATrafficCar>> CarsInside;

	int32 CarsInsideCount = 0;

	FTimerHandle SpawnTimerHandle;

	void ScheduleNextAttempt(float DelaySeconds);
	void RefreshCarsInside();
	float LastSuccessfulSpawnTime = -BIG_NUMBER;

	UPROPERTY()
	ASplineRoad* CachedSpawnRoad = nullptr;

	bool ResolveSpawnRoad();
	bool IsSpawnLaneCongested() const;
	bool IsForcedMergeSpawnLane() const;
};