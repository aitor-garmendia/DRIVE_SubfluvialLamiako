// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TrafficUserComponent.generated.h"


UCLASS( ClassGroup=(Custom), meta=(BlueprintSpawnableComponent) )
class DRIVE_TRAFFICRUNTIME_API UTrafficUserComponent : public UActorComponent
{
	GENERATED_BODY()

public:	
	// Sets default values for this component's properties
	UTrafficUserComponent();
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FVector WorldPos;
	
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FVector WorldVel;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float InfluenceRadiusCm = 250.f;

	UPROPERTY(VisibleAnywhere, Category="Traffic|Debug")
	bool bRegisteredInNetwork = false;

protected:
	// Called when the game starts
	virtual void BeginPlay() override;
	bool bHasValidKinematicState = false;

public:	
	// Called every frame
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;
};
