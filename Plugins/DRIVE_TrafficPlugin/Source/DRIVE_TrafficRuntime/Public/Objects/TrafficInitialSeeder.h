#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficInitialSeeder.generated.h"

class ASplineRoad;
class ATrafficPoolManager;
class ATrafficCar;

USTRUCT(BlueprintType)
struct FTrafficInitialLaneSeedConfig
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	ASplineRoad* Lane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder", meta=(ClampMin="0"))
	int32 CarsToSpawn = 4;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder", meta=(ClampMin="0.0"))
	float StartOffsetCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder", meta=(ClampMin="0.0"))
	float EndOffsetCm = 3000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder", meta=(ClampMin="100.0"))
	float MinSpacingCm = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	float LanePhaseOffsetCm = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	float RandomOffsetCm = 300.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder", meta=(ClampMin="0.0"))
    float ExtraSafetySpacingCm = 400.f;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficInitialSeeder : public AActor
{
	GENERATED_BODY()

public:
	ATrafficInitialSeeder();

protected:
	virtual void BeginPlay() override;

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	ATrafficPoolManager* PoolManagerRef = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	bool bAutoFindPoolManager = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	TArray<FTrafficInitialLaneSeedConfig> LaneSeedConfigs;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	float SpawnZOffsetCm = 35.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	bool bSeedOnBeginPlay = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	float InitialDelaySec = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	bool bRandomizeOffsetInsideSlot = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder")
	bool bLogInitialSeeder = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|InitialSeeder")
	void SeedInitialTraffic();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder|LaneRules")
	bool bBlockHeavyVehiclesOnLeftLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|InitialSeeder|LaneRules")
	bool bLogBlockedHeavyInitialSpawn = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|InitialSeeder|Spawn")
	void SetSpawnWeights(const TArray<TSubclassOf<ATrafficCar>>& CarClasses, const TArray<int32>& NewWeights);

private:
	FTimerHandle InitialSeedTimerHandle;

	bool ResolvePoolManager();
	void SeedLane(const FTrafficInitialLaneSeedConfig& LaneConfig);

	bool IsInitialVehicleClassAllowedOnLane(TSubclassOf<ATrafficCar> CarClass, const ASplineRoad* Lane) const;
	TSubclassOf<ATrafficCar> ChooseInitialVehicleClassForLane(const ASplineRoad* Lane) const;

	TMap<TSubclassOf<ATrafficCar>, int32> CarSpawnWeightsMap;
};