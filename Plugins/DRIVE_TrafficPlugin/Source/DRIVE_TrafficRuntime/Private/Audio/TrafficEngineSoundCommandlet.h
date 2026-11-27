#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "TrafficEngineSoundCommandlet.generated.h"

/**
 * Genera WAV de prueba del sintetizador de motor (sin abrir el juego), uno por tipo de coche:
 * ralenti, aceleracion a fondo con cambios de marcha, levantar el pie y crucero a 50 km/h.
 *
 *   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficEngineSound
 *
 * Salida: Saved/TrafficEngineSound/<coche>.wav y <coche>.csv (rpm, carga y velocidad cada 10 ms).
 */
UCLASS()
class UTrafficEngineSoundCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	virtual int32 Main(const FString& Params) override;
};
