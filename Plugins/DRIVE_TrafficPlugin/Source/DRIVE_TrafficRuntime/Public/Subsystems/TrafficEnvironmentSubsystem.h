// Entorno del trafico: altura del sol para los faros automaticos de noche.
//
// Una sola consulta por segundo para todo el mundo (no una por coche): busca la luz direccional que hace de sol de la
// atmosfera (la del cielo dinamico) y guarda su altura en grados. Las luces de cada coche solo leen ese numero.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficEnvironmentSubsystem.generated.h"

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficEnvironmentSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/** Altura del sol en grados (positiva de dia). 90 si no hay sol en el mundo. */
	float GetSunElevationDeg() const { return SunElevationDeg; }

	/** Igual, desde cualquier objeto del mundo (90 si no hay subsistema). */
	static float GetSunElevationDeg(const UWorld* World);

private:
	void UpdateSun();

	float Timer = 0.f;
	float SunElevationDeg = 90.f;
	bool bLoggedSun = false;
};
