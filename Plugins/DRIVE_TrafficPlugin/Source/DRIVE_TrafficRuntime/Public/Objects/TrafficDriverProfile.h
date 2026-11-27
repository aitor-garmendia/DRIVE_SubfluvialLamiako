#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Math/Interval.h"
#include "TrafficDriverProfile.generated.h"

/**
 * Perfil de conductor (prudente, normal, agresivo, camionero...).
 *
 * Se asigna en ATrafficCar::DriverProfiles (normalmente en el Blueprint de cada vehiculo).
 * Al activarse un coche del pool se elige uno al azar segun SelectionWeight y, dentro de
 * cada rango, se sortea un factor. Los factores MULTIPLICAN los valores del coche (los del
 * Blueprint, o los derivados de la fisica si bAutoDeriveBrakingParams esta activo), de modo
 * que un perfil con todos los rangos a 1 no cambia nada.
 *
 * Crear: Content Browser > Miscellaneous > Data Asset > TrafficDriverProfile.
 */
UCLASS(BlueprintType)
class DRIVE_TRAFFICRUNTIME_API UTrafficDriverProfile : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	/** Nombre legible (para depuracion / metricas). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Driver")
	FText DisplayName;

	/** Peso relativo al elegir entre los perfiles de un coche. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Driver", meta = (ClampMin = "0.0"))
	float SelectionWeight = 1.f;

	// ---------------- Longitudinal ----------------

	/** Multiplica la velocidad maxima deseada. >1 conductor que corre mas. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval DesiredSpeedFactor = FFloatInterval(1.f, 1.f);

	/**
	 * Distancia de seguridad: escala el tiempo de headway y el hueco minimo del IDM
	 * (se aplica como DriverHeadwayFactor, limitado internamente a [0.75, 2.2]).
	 * >1 prudente, <1 agresivo.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval HeadwayFactor = FFloatInterval(1.f, 1.f);

	/** Multiplica la aceleracion maxima del IDM. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval MaxAccelFactor = FFloatInterval(1.f, 1.f);

	/** Multiplica la deceleracion comoda del IDM (>1 frena mas tarde y mas fuerte). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval ComfortDecelFactor = FFloatInterval(1.f, 1.f);

	/** Velocidad deseada respecto al limite del carril (1 = el limite; 1,05 = 52,5 en una via de 50). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval SpeedVsLimitFactor = FFloatInterval(1.f, 1.f);

	/** Multiplica la aceleracion lateral que tolera en curvas y giros. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal")
	FFloatInterval CurveLateralAccelFactor = FFloatInterval(1.f, 1.f);

	/** Tiempo de reaccion al arrancar detras de un coche que se pone en marcha (s). 0 = sin retraso. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Longitudinal", meta = (ClampMin = "0"))
	FFloatInterval StartReactionSec = FFloatInterval(0.f, 0.f);

	// ---------------- Cruces y glorietas ----------------

	/** Multiplica el hueco critico de ceda, stop y glorieta. <1 acepta huecos mas cortos. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Junctions")
	FFloatInterval CriticalGapFactor = FFloatInterval(1.f, 1.f);

	// ---------------- Cambio de carril ----------------

	/**
	 * Escala los huecos temporales que se aceptan para cambiar de carril
	 * (Normal_T_Front / Normal_T_Back / Normal_T_Merge). <1 acepta huecos mas pequenos.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LaneChange")
	FFloatInterval LaneChangeGapFactor = FFloatInterval(1.f, 1.f);

	/** Multiplica la duracion de la maniobra de cambio de carril. <1 maniobra mas brusca. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LaneChange")
	FFloatInterval LaneChangeDurationFactor = FFloatInterval(1.f, 1.f);

	/** Multiplica el tiempo minimo entre cambios de carril. <1 cambia de carril mas a menudo. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "LaneChange")
	FFloatInterval LaneChangeCooldownFactor = FFloatInterval(1.f, 1.f);
};
