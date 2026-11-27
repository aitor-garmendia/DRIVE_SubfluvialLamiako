#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "TrafficSettings.generated.h"

/**
 * Reparto de un rasgo del conductor en la poblacion: factor = Media + Desviacion * x (o Media * exp(Desviacion * x)
 * si bLogNormal), recortado a [Min, Max]. x ~ N(0,1) correlacionado con la "decision" del conductor (ver
 * UTrafficSettings::DriverTraitCorrelation).
 */
USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FTrafficDriverTraitDistribution
{
	GENERATED_BODY()

	UPROPERTY(Config, EditAnywhere, Category = "Driver")
	float Mean = 1.f;

	UPROPERTY(Config, EditAnywhere, Category = "Driver", meta = (ClampMin = "0"))
	float StdDev = 0.f;

	UPROPERTY(Config, EditAnywhere, Category = "Driver")
	float Min = 1.f;

	UPROPERTY(Config, EditAnywhere, Category = "Driver")
	float Max = 1.f;

	/** Reparto log-normal (tiempos: asimetrico, cola larga hacia valores altos). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver")
	bool bLogNormal = false;

	FTrafficDriverTraitDistribution() = default;
	FTrafficDriverTraitDistribution(float InMean, float InStdDev, float InMin, float InMax, bool bInLogNormal = false)
		: Mean(InMean), StdDev(InStdDev), Min(InMin), Max(InMax), bLogNormal(bInLogNormal) {}
};

/**
 * Ajustes globales del sistema de trafico.
 * Project Settings > Plugins > DRIVE Traffic. Se guardan en Config/DefaultGame.ini.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "DRIVE Traffic"))
class DRIVE_TRAFFICRUNTIME_API UTrafficSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UTrafficSettings();

	static const UTrafficSettings* Get() { return GetDefault<UTrafficSettings>(); }

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	// ===================== LOD DE SIMULACION =====================

	/**
	 * Coches lejos del jugador dejan de simular fisica Chaos y se mueven con un modelo
	 * cinematico (bicicleta) que reutiliza la misma IA (acelerador/freno/volante).
	 * Consola: traffic.LOD.Enable 0/1 lo sobreescribe en runtime.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD")
	bool bEnableSimulationLOD = true;

	/** Distancia (cm) al punto de vista mas cercano a partir de la cual el coche pasa a cinematico. */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD", meta = (ClampMin = "1000", Units = "cm"))
	float KinematicEnterDistanceCm = 12000.f;

	/** Distancia (cm) por debajo de la cual vuelve a fisica completa. Menor que la de entrada (histeresis). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD", meta = (ClampMin = "500", Units = "cm"))
	float KinematicExitDistanceCm = 9000.f;

	/** Cada cuanto se reevalua el LOD de todos los coches. */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD", meta = (ClampMin = "0.02", Units = "s"))
	float LODUpdateIntervalSec = 0.25f;

	/** Maximo de cambios de modo por evaluacion (reparte picos de coste al activar/desactivar fisica). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD", meta = (ClampMin = "1"))
	int32 MaxLODSwitchesPerUpdate = 16;

	/** Aceleracion maxima del modelo cinematico con acelerador a fondo (cm/s^2). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "CentimetersPerSecondSquared"))
	float KinematicMaxAccelCmps2 = 300.f;

	/** Deceleracion maxima del modelo cinematico con freno a fondo (cm/s^2). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "CentimetersPerSecondSquared"))
	float KinematicMaxBrakeCmps2 = 800.f;

	/** Deceleracion por rozamiento/resistencia sin acelerador ni freno (cm/s^2). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "CentimetersPerSecondSquared"))
	float KinematicCoastDecelCmps2 = 40.f;

	/** Batalla por defecto si no se puede deducir de las ruedas (cm). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "cm"))
	float KinematicDefaultWheelbaseCm = 270.f;

	/** Angulo maximo de giro de ruedas por defecto si no se puede leer de las ruedas (grados). */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "deg"))
	float KinematicDefaultMaxSteerDeg = 40.f;

	/** Cada cuanto se traza el suelo bajo un coche cinematico. Entre trazas se usa el plano del ultimo impacto. */
	UPROPERTY(Config, EditAnywhere, Category = "Simulation LOD|Kinematic", meta = (Units = "s"))
	float KinematicGroundTraceIntervalSec = 0.1f;

	// ===================== CONTROL =====================

	/**
	 * Velocidad (unidades de pedal por segundo) a la que se suelta el freno cuando el coche
	 * quiere acelerar. Antes era 0.1 por frame (= 6/s a 60 FPS), lo que hacia el comportamiento
	 * dependiente de los FPS.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Control", meta = (ClampMin = "0.1"))
	float BrakeReleaseRatePerSec = 6.0f;

	/** Igual que BrakeReleaseRatePerSec, pero cooperando en una incorporacion (antes 0.08/frame). */
	UPROPERTY(Config, EditAnywhere, Category = "Control", meta = (ClampMin = "0.1"))
	float CooperativeBrakeReleaseRatePerSec = 4.8f;

	// ===================== POBLACION DE CONDUCTORES =====================
	// Cada coche que se activa (o se recicla del pool) recibe un conductor nuevo con sus rasgos. Solo se usa si el
	// coche no tiene perfiles propios (ATrafficCar::DriverProfiles, data assets). Los rasgos estan correlacionados con
	// una "decision" comun: el conductor decidido va algo mas rapido, deja menos distancia, acepta huecos mas cortos y
	// reacciona antes. Las medias son 1 (o los valores de referencia): la capacidad calibrada de cruces y glorietas
	// (huecos criticos de HCM) se conserva en media. Consola: traffic.Driver.Population 0/1.

	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	bool bEnableDriverPopulation = true;

	/** Correlacion de cada rasgo con la decision del conductor (0 = rasgos independientes, 1 = un solo eje). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population", meta = (ClampMin = "0", ClampMax = "1"))
	float DriverTraitCorrelation = 0.6f;

	/** Tope de velocidad del vehiculo para los conductores de la poblacion (km/h): la velocidad deseada sale del limite
	 *  del carril x SpeedVsLimit. Sustituye al maximo aleatorio de los perfiles de via del Blueprint (el de autovia de
	 *  CitySample, 58-78 km/h, dejaba a todos a ~65 en una autovia a 120). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population", meta = (ClampMin = "30"))
	float CarMaxSpeedKmh = 150.f;

	/** Igual para furgonetas y camiones (VehicleType Van/Truck): 90 km/h, el limite de los camiones en autovia. */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population", meta = (ClampMin = "30"))
	float HeavyVehicleMaxSpeedKmh = 90.f;

	/** Velocidad deseada respecto al limite del carril. Vias urbanas espanolas: media algo por debajo del limite,
	 *  desviacion ~5 %; se recorta en +8 % (54 km/h en una via de 50). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution SpeedVsLimit = FTrafficDriverTraitDistribution(0.97f, 0.05f, 0.85f, 1.08f);

	/** Tiempo de seguimiento (T del IDM): factor sobre el del coche. Log-normal. */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution Headway = FTrafficDriverTraitDistribution(1.f, 0.2f, 0.75f, 1.6f, true);

	/** Aceleracion maxima del IDM (arrancadas). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution MaxAccel = FTrafficDriverTraitDistribution(1.f, 0.15f, 0.7f, 1.4f);

	/** Deceleracion comoda del IDM (>1 frena mas tarde y mas fuerte). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution ComfortDecel = FTrafficDriverTraitDistribution(1.f, 0.12f, 0.8f, 1.3f);

	/** Aceleracion lateral que tolera en curvas y giros (la velocidad de paso escala con su raiz). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution CurveLateralAccel = FTrafficDriverTraitDistribution(1.f, 0.1f, 0.8f, 1.25f);

	/** Hueco critico de ceda, stop y glorieta: factor sobre el de referencia (HCM). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution CriticalGap = FTrafficDriverTraitDistribution(1.f, 0.1f, 0.8f, 1.25f);

	/** Tiempo de reaccion al arrancar detras de un coche que se pone en marcha (s), desde que el de delante pasa de
	 *  0,5 m/s. Log-normal, mediana 0,6 s. Sumado a lo que tarda el propio coche en moverse (~0,5 s) da un arranque
	 *  ~1,0-1,6 s despues del de delante, como en las colas reales (con todos iguales salia 0,4 s: cola "en tren"). */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population")
	FTrafficDriverTraitDistribution StartReactionSec = FTrafficDriverTraitDistribution(0.6f, 0.35f, 0.3f, 1.6f, true);

	/** Parte del tiempo de reaccion que se aplica cuando arranca por decision propia (primero en la linea de un ceda,
	 *  stop o glorieta): ya esta mirando el hueco y anticipa. */
	UPROPERTY(Config, EditAnywhere, Category = "Driver Population", meta = (ClampMin = "0", ClampMax = "1"))
	float StartReactionAnticipation = 0.4f;
};
