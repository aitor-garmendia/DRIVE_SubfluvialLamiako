#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "VehicleListComponent.generated.h"

USTRUCT(BlueprintType)
struct FVehicleNode
{
	GENERATED_BODY()

	UPROPERTY() TWeakObjectPtr<AActor> Vehicle;
	// Posición longitudinal del centro del vehículo sobre el spline
	UPROPERTY()
	float Distance = 0.f;

	// Velocidad longitudinal del vehículo
	UPROPERTY()
	float Speed = 0.f;

	// Semilongitud del vehículo en cm
	UPROPERTY()
	float HalfLengthCm = 0.f;

	// Lo que sobresale ademas por detras (remolque)
	UPROPERTY()
	float RearExtraCm = 0.f;
};

UCLASS( ClassGroup=(Traffic), meta=(BlueprintSpawnableComponent) )
class DRIVE_TRAFFICRUNTIME_API UVehicleListComponent : public UActorComponent
{
	GENERATED_BODY()

public:	
	UVehicleListComponent();

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

public:	
	UFUNCTION(BlueprintCallable)
	void RegisterVehicle(AActor* Vehicle, float DistanceAlongSpline, float Speedms, float HalfLengthCm, float RearExtraCm = 0.f);

	UFUNCTION(BlueprintCallable)
	void UpdateVehicleData(AActor* Vehicle, float DistanceAlongSpline, float Speedms, float HalfLengthCm, float RearExtraCm = 0.f);

	UFUNCTION(BlueprintCallable)
	void UpdateAndSort();

	UFUNCTION(BlueprintPure)
	AActor* GetLeader(AActor* Vehicle) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Update")
	float UpdateInterval = 0.02f;

	UFUNCTION(BlueprintCallable)
	void UnregisterVehicle(AActor* Vehicle);

	UFUNCTION(BlueprintPure)
	bool GetDistanceOf(AActor* Vehicle, float& OutDistanceAlongSpline) const;

	UFUNCTION(BlueprintPure)
	void GetNeighborsByDistance(float DistanceAlongSpline, AActor*& OutPred, AActor*& OutSucc) const;

	//Helper
	bool GetLeaderData(AActor* Vehicle, AActor*&OutLeader, float& OutLeaderDist, float& OutLeaderSpeedMS) const;
	bool bDebugList = false;
	bool GetVehicleBounds(AActor* Vehicle, float& OutRearS, float& OutFrontS) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Topology")
	bool bLoopLane = false;

	UFUNCTION(BlueprintPure, Category="Traffic|Vehicles")
	int32 GetVehicleCount() const;

	UFUNCTION(BlueprintPure, Category="Traffic|Vehicles")
	float GetAverageSpeedMs() const;

private:
	void EnsureSorted() const;

	UPROPERTY() TArray<FVehicleNode> Vehicles;
	TMap<TWeakObjectPtr<AActor>, int32> IndexByVehicle;

	mutable bool bOrderDirty = false;
	FTimerHandle UpdateTimerHandle;
};
