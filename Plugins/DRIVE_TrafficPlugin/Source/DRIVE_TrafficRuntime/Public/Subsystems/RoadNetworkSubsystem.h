#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "RoadNetworkSubsystem.generated.h"

//Forward Declaration
class ASplineRoad;
class UTrafficUserComponent;

USTRUCT()
struct FAdjacency
{
	GENERATED_BODY()
	UPROPERTY() TWeakObjectPtr<ASplineRoad> Left;
	UPROPERTY() TWeakObjectPtr<ASplineRoad> Right;
	UPROPERTY() TArray<TWeakObjectPtr<ASplineRoad>> Next;
};

USTRUCT(BlueprintType)
struct FTrafficLaneObstacle
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<AActor> ObstacleActor;

	UPROPERTY()
	TWeakObjectPtr<ASplineRoad> Lane;

	UPROPERTY()
	float S = 0.f;

	UPROPERTY()
	float BlockRadiusCm = 650.f;

	UPROPERTY()
	float StopBeforeObstacleCm = 700.f;

	UPROPERTY()
	bool bActive = true;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API URoadNetworkSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	//Register methods
	void RegisterLane(ASplineRoad* Lane,
					  ASplineRoad* LeftParallel,
					  ASplineRoad* RightParallel,
					  const TArray<ASplineRoad*>& NextRoads);

	void RegisterPlayer(UTrafficUserComponent* InPlayer);

	bool HasPlayer() const { return Player.IsValid(); }
    FVector GetPlayerPosition() const;
	FVector GetPlayerVelocity() const;

	const FAdjacency* GetAdjacency(const ASplineRoad* Lane) const;

	UFUNCTION(Exec) void Traffic_DumpNetwork() const;
	UFUNCTION(BlueprintCallable, Category="Traffic|Debug") void DebugPrintSummary() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Obstacles")
	void RegisterObstacle(AActor* ObstacleActor, ASplineRoad* Lane, float S, float BlockRadiusCm, float StopBeforeObstacleCm);

	UFUNCTION(BlueprintCallable, Category="Traffic|Obstacles")
	void UnregisterObstacle(AActor* ObstacleActor);
	bool GetNearestObstacleAhead(const ASplineRoad* Lane, float CurrentS, float LookAheadCm, FTrafficLaneObstacle& OutObstacle, float& OutDistanceToObstacleCm) const;

	const TArray<TWeakObjectPtr<ASplineRoad>>& GetRegisteredLanes() const
	{
		return Lanes;
	}

private:
	//Index
	UPROPERTY() TArray<TWeakObjectPtr<ASplineRoad>> Lanes;
	UPROPERTY() TMap<TWeakObjectPtr<ASplineRoad>, FAdjacency> Adjacency;
	
	//Player
	UPROPERTY() TWeakObjectPtr<UTrafficUserComponent> Player;

	UPROPERTY()
	TArray<FTrafficLaneObstacle> Obstacles;
};
