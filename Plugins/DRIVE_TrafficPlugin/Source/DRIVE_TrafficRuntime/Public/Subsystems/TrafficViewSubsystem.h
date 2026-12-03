// Vista de trafico, como en los programas de microsimulacion: oscurece la escena y tine cada coche entero segun su velocidad
// (rojo = parado, amarillo = lento, verde = a la velocidad de su carril). Lo hace un postproceso con el stencil de cada coche
// (M_TrafficView): no cambia los materiales de los coches ni el mapa. Solo en partida.
// Consola: traffic.View 1. Linea de comandos: -TrafficView. Tambien desde el panel "Red de trafico".
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficViewSubsystem.generated.h"

class APlayerController;
class APostProcessVolume;
class ATrafficCar;
class UCanvas;
class UMaterialInstanceDynamic;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficViewSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	UFUNCTION(BlueprintCallable, Category = "Traffic|View")
	static void SetTrafficViewEnabled(bool bEnabled);

	UFUNCTION(BlueprintPure, Category = "Traffic|View")
	static bool IsTrafficViewEnabled();

	/** Color de la vista para Ratio = velocidad / velocidad del carril: 0 rojo, 0,5 amarillo, 1 verde. */
	static FLinearColor SpeedColor(float Ratio);

	/** Velocidad del coche entre la de su carril (0..1). */
	static float SpeedRatio(const ATrafficCar& Car);

private:
	void DrawView(UCanvas* Canvas, APlayerController* PC);
	void StartView();
	void StopView();
	void TintCars();
	static void SetCarStencil(ATrafficCar& Car, int32 Value);

	UPROPERTY(Transient)
	TObjectPtr<APostProcessVolume> Volume;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> Material;

	/** Stencil puesto a cada coche, para no repetirlo si no cambia. */
	TMap<TWeakObjectPtr<ATrafficCar>, int32> Stencils;
	int32 PreviousCustomDepth = -1;
	bool bActive = false;
	FDelegateHandle DrawHandle;
};
