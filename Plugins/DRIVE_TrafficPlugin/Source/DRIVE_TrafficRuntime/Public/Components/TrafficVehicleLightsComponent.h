// Luces de vehiculos de trafico (freno, intermitentes, warning, faros) sin luces dinamicas.
//
// No crea ningun LightComponent ni materiales dinamicos: escribe Custom Primitive Data (CPD)
// en la malla del coche y el material de luces (M_TrafficVehicleLights) enciende cada zona
// segun la mascara de color de vertice LightMask (R=posicion/freno, G=intermitente izq.,
// B=intermitente der., A=faros/diurna). El parpadeo lo hace el propio material con el tiempo.
//
// Indices CPD (deben coincidir con el material):
//   0 = posicion (piloto trasero), 1 = freno, 2 = intermitente izq., 3 = intermitente der.,
//   4 = faros (1) / luz diurna (DaytimeRunningLevel), 5 = fase de parpadeo (aleatoria por coche)

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TrafficVehicleLightsComponent.generated.h"

class ATrafficCar;
class UPrimitiveComponent;

UCLASS(ClassGroup=(Traffic), meta=(BlueprintSpawnableComponent))
class DRIVE_TRAFFICRUNTIME_API UTrafficVehicleLightsComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/** Tag de componente: las mallas del coche con este tag reciben el CPD de luces (y la pintura, ver
	 *  UTrafficVehiclePaintComponent). Coches con estructura tipo CitySample (carroceria y ruedas como mallas estaticas
	 *  Nanite + malla de transparentes). Si ningun componente lo lleva, se usa la malla esqueletica como hasta ahora. */
	static const FName VisualTag;

	UTrafficVehicleLightsComponent();

	/** Primer indice de Custom Primitive Data usado (ocupa 6 floats). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Lights")
	int32 CustomDataBaseIndex = 0;

	/** Frecuencia de evaluacion del estado del coche (Hz). El parpadeo no depende de esto. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="1", ClampMax="30"))
	float UpdateRateHz = 10.f;

	/** Freno encendido por encima de este valor de freno suavizado (0..1). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	float BrakeOnThreshold = 0.08f;

	/** Por debajo de esta velocidad el coche se considera detenido y mantiene el freno pisado. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	float StoppedSpeedKmh = 2.f;

	/** Luz de freno tambien al decelerar mas que esto (cm/s2) sin pisar el freno: el freno motor de Chaos llega a
	 *  1-2 m/s2 y, visto desde atras, un coche que frena fuerte sin luces no es creible. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float BrakeLightDecelCmps2 = 150.f;

	/** Tiempo minimo (s) encendida la luz de freno. El controlador da toques de freno de 0,2-0,4 s (un cuarto de las
	 *  frenadas) y la luz parpadeaba; un conductor mantiene el pedal mas tiempo. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float BrakeLightMinOnSec = 0.8f;

	/** Desplazamiento lateral minimo (cm) hacia el carril destino para poner el intermitente. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	float LaneChangeSideThresholdCm = 40.f;

	/** Intermitente antes de un giro en cruce o de la salida de una glorieta: con esta antelacion (s) a la velocidad
	 *  actual... */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float IndicatorLeadSec = 4.f;

	/** ...y como minimo a esta distancia (cm) de la linea. Antes se encendia en todo el carril de acceso (130 m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float IndicatorMinLeadCm = 3000.f;

	/** Glorieta: intermitente derecho cuando la siguiente salida es la mia (ya pasada la anterior) y esta a menos de
	 *  esto (cm). Al entrar no se senaliza, salvo si se toma la primera salida (glorieta de un carril, criterio DGT). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float RoundaboutExitSignalMaxCm = 5000.f;

	/** Autocancelacion: el intermitente se apaga al llevar esto (cm) en el carril de salida (volante enderezado). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float IndicatorCancelAfterExitCm = 800.f;

	/** Frecuencia de parpadeo (Hz); debe coincidir con BlinkHz del material. Se usa para que el primer destello salga
	 *  encendido nada mas poner el intermitente, como en un coche real. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0.1"))
	float BlinkHz = 1.5f;

	/** Estado actual (diagnostico y pruebas). */
	bool IsBrakeLightOn() const { return Current.Brake > 0.5f; }
	/** -1 izquierdo, +1 derecho, 2 warning, 0 ninguno. */
	int32 GetIndicatorState() const { return (Current.IndL > 0.5f && Current.IndR > 0.5f) ? 2 : (Current.IndL > 0.5f ? -1 : (Current.IndR > 0.5f ? 1 : 0)); }

	/** Nivel de la zona de faros cuando los faros estan apagados (luz diurna). 0 = apagada. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0", ClampMax="1"))
	float DaytimeRunningLevel = 0.35f;

	/** Forzar faros en este coche independientemente del ajuste global. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	bool bForceHeadlights = false;

	/** Faros automaticos: en tuneles (obligatorios, RGC) y de noche (sol por debajo del umbral de cada conductor). Sin
	 *  coste de render (solo cambia un dato del material) y sin consultas fisicas: el tunel sale de los tramos del
	 *  carril (ASplineRoad::TunnelRangesS) y la noche de UTrafficEnvironmentSubsystem (una consulta por segundo). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	bool bAutoHeadlights = true;

	/** Altura del sol (grados) por debajo de la cual se encienden de noche; cada conductor +-NightThresholdJitterDeg. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	float NightSunElevationDeg = 3.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights", meta=(ClampMin="0"))
	float NightThresholdJitterDeg = 3.f;

	/** Antelacion (cm) con la que se encienden antes de la boca del tunel: cada conductor entre X e Y. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	FVector2D TunnelLeadRangeCm = FVector2D(3000.f, 7000.f);

	/** Distancia (cm) tras la salida del tunel con los faros aun encendidos: cada conductor entre X e Y. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Lights")
	FVector2D TunnelHoldRangeCm = FVector2D(3000.f, 8000.f);

	/** Faros encendidos ahora (diagnostico y pruebas). */
	bool AreHeadlightsOn() const { return Current.Head >= 0.99f; }

	/** Motivo de los faros: 0 apagados, 1 global o forzado, 2 noche, 3 tunel. */
	int32 GetHeadlightsReason() const { return HeadlightsReason; }

	/** Enciende/apaga los faros (y pilotos de posicion) de todo el trafico. Equivale a traffic.Lights.Headlights. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Lights")
	static void SetGlobalHeadlights(bool bOn);

	UFUNCTION(BlueprintPure, Category="Traffic|Lights")
	static bool AreGlobalHeadlightsOn();

	/** Fuerza una reevaluacion inmediata (p.ej. al reciclar el coche del pool). */
	UFUNCTION(BlueprintCallable, Category="Traffic|Lights")
	void RefreshNow();

protected:
	virtual void BeginPlay() override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	struct FLightState
	{
		float Tail = 0.f, Brake = 0.f, IndL = 0.f, IndR = 0.f, Head = 0.f;
		bool operator==(const FLightState& O) const
		{
			return Tail == O.Tail && Brake == O.Brake && IndL == O.IndL && IndR == O.IndR && Head == O.Head;
		}
	};

	FLightState ComputeState();
	void ApplyState(const FLightState& S, bool bForce);
	int32 ComputeTurnSide() const; // -1 izquierda, +1 derecha, 0 ninguno
	/** Hay tunel entre la posicion del coche y AheadCm por delante (en su carril o en los siguientes). */
	bool IsTunnelAhead(const ATrafficCar* C, float AheadCm) const;

	// Faros automaticos: umbrales propios de este conductor (se sortean una vez) y estado.
	bool bAutoRandomized = false;
	float MyNightThresholdDeg = 3.f;
	float MyTunnelLeadCm = 5000.f;
	float MyTunnelHoldCm = 5000.f;
	bool bNightOn = false;
	float TunnelHoldUntilSec = -1.f;
	int32 HeadlightsReason = 0;

	// Luz de freno: deceleracion medida entre evaluaciones y tiempo minimo encendida.
	float PrevTimeSec = -1.f;
	float PrevSpeedCms = 0.f;
	float SmoothedAccelCmps2 = 0.f;
	float BrakeOnUntilSec = -1.f;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UPrimitiveComponent>> TargetMeshes;

	/** Escribe un valor de CPD en todas las mallas del coche que llevan las luces. */
	void SetCPD(int32 Index, float Value);

	TWeakObjectPtr<ATrafficCar> Car;
	FLightState Current;
	bool bHasApplied = false;
};
