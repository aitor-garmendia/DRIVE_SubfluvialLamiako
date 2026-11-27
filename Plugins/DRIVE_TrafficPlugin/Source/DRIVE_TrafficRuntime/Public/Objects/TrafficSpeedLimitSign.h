#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficSpeedLimitSign.generated.h"

class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficSpeedLimitSign : public AActor
{
    GENERATED_BODY()

public:
    ATrafficSpeedLimitSign();

protected:
    virtual void BeginPlay() override;

public:
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|SpeedSign")
    bool Active = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|SpeedSign")
    int32 Velocity = 80;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|SpeedSign")
    ASplineRoad* AffectedLane = nullptr;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|SpeedSign")
    float SignS = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|SpeedSign")
    bool bAutoBindToNearestLane = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|SpeedSign")
    bool bDebugSpeedSign = false;

    UFUNCTION(BlueprintCallable, Category="Traffic|SpeedSign")
    bool RebindToNearestLane();

    UFUNCTION(BlueprintCallable, Category="Traffic|SpeedSign")
    void RegisterSpeedLimit();
};