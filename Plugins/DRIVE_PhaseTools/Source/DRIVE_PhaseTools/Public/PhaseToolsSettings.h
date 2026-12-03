#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "PhaseToolsSettings.generated.h"

/** Lo que cada usuario ha elegido ver en cada mapa. Es solo suyo: no cambia el mapa ni el proyecto. */
UCLASS(config = EditorPerProjectUserSettings)
class UPhaseToolsSettings : public UObject
{
	GENERATED_BODY()

public:
	/** Mapa -> fases visibles, separadas por '|'. Sin entrada: el mapa se ve como viene. */
	UPROPERTY(config)
	TMap<FString, FString> ShownPhases;
};
