// Ajuste de fisica realista para los coches del trafico (Chaos Vehicles).
//
// Chaos trae por defecto valores pensados para un juego: agarre de 2,5-3,2 g (FrictionForceMultiplier
// sobre el material fisico por defecto, rozamiento 0,7), centro de masas a ~80 cm, sin ABS y una caja
// automatica que, con GearChangeTime > 0, sube en cascada hasta la ultima marcha (el motor se revoluciona
// en punto muerto por encima de ChangeUpRPM). Con eso los coches vuelcan antes de derrapar y apenas
// aceleran por encima de ~50 km/h. Este perfil se aplica al crear el coche, sin tocar los Blueprints.
// Medido con el banco de pruebas (ATrafficVehicleTestBench, TrafficCircuito.bat fisica).

#pragma once

#include "CoreMinimal.h"
#include "TrafficPhysicsTuning.generated.h"

USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FTrafficPhysicsTuning
{
	GENERATED_BODY()

	/** Aplicar el perfil al crear el coche (tambien se puede desactivar con traffic.Physics.Tuning 0). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	bool bEnabled = true;

	/** Rozamiento neumatico-asfalto del eje delantero sobre el material fisico por defecto (asfalto seco ~1,0).
	 *  En otros materiales escala con su rozamiento. 0 = no tocar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", UIMin="0.5", UIMax="1.5"))
	float FrontTireMu = 1.0f;

	/** Igual para el eje trasero. Algo mayor que el delantero: Chaos no tiene sensibilidad a la carga y,
	 *  con el mismo valor en los dos ejes, los coches sobrevirian y trompean en el limite. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", UIMin="0.5", UIMax="1.5"))
	float RearTireMu = 1.1f;

	/** Agarre calculado con la carga estatica de cada rueda (WheelLoadRatio = 0). Chaos mezcla la fuerza de su
	 *  muelle con la de reposo, pero esa fuerza solo suma ~50 % del peso (al coche lo sostiene la restriccion del
	 *  solver): con WheelLoadRatio 0,5 el agarre real es ~75 % del indicado. Nota: Chaos guarda esta configuracion
	 *  en el objeto por defecto de la clase de rueda, asi que afecta a todos los coches con esa clase de rueda. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	bool bStaticWheelLoadForGrip = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	bool bABS = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	bool bTractionControl = true;

	/** Par de freno maximo por rueda (Nm). 0 = no tocar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0"))
	float FrontBrakeTorqueNm = 3000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0"))
	float RearBrakeTorqueNm = 1500.f;

	/** Rozamiento de los neumaticos mientras frena fuerte (pedal > 0,3), en las cuatro ruedas. 0 = el de cada eje.
	 *  Chaos calcula el agarre con la carga estatica (sin transferencia de carga): el mismo rozamiento sirve para frenar
	 *  y para girar. En un coche real la transferencia lateral resta agarre en curva (0,9-1,0 g) pero no al frenar en
	 *  recto (~1,1 g con ABS, 100-0 en ~35 m): con un solo valor o la curva o la frenada salian mal. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", UIMin="0.8", UIMax="1.3"))
	float BrakingTireMu = 1.1f;

	/** Ritmo al que sube el freno (unidades de pedal por segundo; 0 = el del Blueprint). Los BP traen 1/s: un frenazo
	 *  tardaba un segundo entero en llegar a fondo (frenada 100-0 de 47 m con 1,03 g de pico). Un conductor con
	 *  asistente de frenada tiene la presion maxima en ~0,15-0,2 s. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0"))
	float BrakeRiseRate = 6.f;

	/** Ritmo al que se suelta el freno (/s; 0 = el del Blueprint, 1/s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0"))
	float BrakeFallRate = 4.f;

	/** Ritmo al que se levanta el acelerador (/s; 0 = el del Blueprint, 2/s: al frenar seguia empujando medio segundo). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0"))
	float ThrottleFallRate = 6.f;

	/** Cambio sin punto muerto (GearChangeTime = 0), como un cambio de doble embrague. Evita la cascada de marchas. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	bool bInstantGearChange = true;

	/** Altura del centro de masas sobre el plano de apoyo de las ruedas (cm). Turismo ~55, furgoneta/pick-up ~70.
	 *  0 = no tocar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", UIMin="40", UIMax="100"))
	float CenterOfMassHeightCm = 55.f;

	/** Igual para furgonetas y camiones (VehicleType Van/Truck). 0 = usar CenterOfMassHeightCm. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", UIMin="40", UIMax="120"))
	float HeavyVehicleCenterOfMassHeightCm = 70.f;

	/** Parte del peso sobre el eje delantero (0,5-0,65 en turismos de motor delantero; un 60/40 es 0,6): coloca el
	 *  centro de masas a lo largo de la batalla. Sin esto queda donde lo pone el cuerpo fisico (~50/50, la caja del
	 *  chasis), y un traccion delantera tiene menos traccion y frena distinto que el real. 0 = no tocar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(ClampMin="0", ClampMax="0.8", UIMin="0.4", UIMax="0.7"))
	float FrontAxleLoadFraction = 0.f;

	/** Barra estabilizadora (RollbarScaling de Chaos, que trae 0,15: casi nada). Reparte la diferencia de carga entre las
	 *  ruedas de un mismo eje y reduce el balanceo en curva. <0 = no tocar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics", meta=(UIMin="0", UIMax="1"))
	float RollbarScaling = 0.4f;

	// ---------------- Cambio de marchas de la IA ----------------
	// La automatica de Chaos cambia siempre a las mismas rpm (ChangeUpRPM), pise mucho o poco: con revoluciones reales
	// un coche que circula tranquilo por ciudad iria a 4500-6000 rpm. Con esto la IA elige la marcha como una caja
	// automatica real: cambia pronto con poco pie y estira las marchas cuando acelera fuerte (fracciones de MaxRPM).

	/** La IA elige la marcha (desactiva la automatica de Chaos). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox")
	bool bAIShiftSchedule = true;

	/** Sube de marcha a esta fraccion de MaxRPM con poco pie (gasolina ~0,35-0,4; diesel ~0,35 de un MaxRPM menor). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox", meta=(ClampMin="0.1", ClampMax="1"))
	float UpshiftLightRpmFraction = 0.36f;

	/** Sube de marcha a esta fraccion de MaxRPM con el acelerador a fondo. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox", meta=(ClampMin="0.1", ClampMax="1"))
	float UpshiftFullRpmFraction = 0.92f;

	/** Reduce por debajo de esta fraccion de MaxRPM con poco pie (nunca por debajo de 1,3 x ralenti). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox", meta=(ClampMin="0", ClampMax="1"))
	float DownshiftLightRpmFraction = 0.2f;

	/** Reduce por debajo de esta fraccion de MaxRPM con el acelerador a fondo (kickdown). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox", meta=(ClampMin="0", ClampMax="1"))
	float DownshiftFullRpmFraction = 0.5f;

	/** Tiempo minimo entre dos cambios (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Gearbox", meta=(ClampMin="0"))
	float MinShiftIntervalSec = 0.8f;
};
