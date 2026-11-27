// Carga un nivel de trafico ENCIMA del mapa que se abre (p.ej. el Subfluvial): asi el mapa principal no se toca ni se
// vuelve a guardar. Se activa por linea de comandos:  -TrafficLevel=/Game/TrafficSystem/Subfluvial/TraficoSubfluvial
// Los actores del nivel de trafico estan en coordenadas absolutas del mapa, asi que se carga sin desplazamiento.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficLevelStreamerSubsystem.generated.h"

class ULevelStreamingDynamic;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficLevelStreamerSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Carga el nivel de trafico indicado (ruta de paquete del .umap). Devuelve false si no existe. */
	UFUNCTION(BlueprintCallable, Category = "Traffic")
	bool LoadTrafficLevel(const FString& LevelPackage);

private:
	/** -TrafficQuitarActores=ClaseA,ClaseB: destruye esos actores (o derivados) antes de su BeginPlay y limpia su overlay. */
	void RemoveActorsByClass(UWorld& InWorld, const FString& ClassList);

	UPROPERTY()
	TObjectPtr<ULevelStreamingDynamic> Loaded;
};
