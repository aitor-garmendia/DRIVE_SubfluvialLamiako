#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "TrafficCircuitMapCommandlet.generated.h"

/**
 * Genera el nivel de pruebas con normativa espanola /Game/TrafficSystem/Circuito/CircuitoES:
 * circuito cerrado de carretera convencional, glorieta de 3 ramales y cruce en T con ceda el paso.
 *
 *   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficCircuitMap
 *
 * Necesita antes Tools/CircuitoES/exportar_senales.py (texturas de senales) e importar_ue.py
 * (materiales base).
 */
UCLASS()
class UTrafficCircuitMapCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UTrafficCircuitMapCommandlet();
	virtual int32 Main(const FString& Params) override;
};
