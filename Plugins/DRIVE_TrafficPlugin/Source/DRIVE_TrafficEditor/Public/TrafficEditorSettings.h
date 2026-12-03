#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "TrafficEditorSettings.generated.h"

/** Ajustes del panel de trafico, por usuario (no se comparten con el proyecto). */
UCLASS(config = EditorPerProjectUserSettings)
class UTrafficEditorSettings : public UObject
{
	GENERATED_BODY()

public:
	/** Cargar el mapa de trafico encima del mapa abierto al pulsar Play. */
	UPROPERTY(config)
	bool bTrafficOnPlay = false;

	UPROPERTY(config)
	FString TrafficMap = TEXT("/Game/TrafficSystem/Subfluvial/TraficoSubfluvial");
};
