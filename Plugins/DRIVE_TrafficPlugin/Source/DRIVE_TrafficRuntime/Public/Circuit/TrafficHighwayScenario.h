// Escenarios de prueba en la autovia (nivel AutoviaES, -TrafficScenario=av*). Los lanza ATrafficCircuitPopulator.
//
//   avlibre      2 coches por carril sin interaccion: velocidad de crucero y si se quedan en su carril.
//   avadelanta   furgoneta lenta (80 km/h) en el carril derecho y un coche rapido detras: adelantamiento por la
//                izquierda y vuelta al derecho.
//   avderecha    un coche solo en el carril izquierdo: debe volver al derecho de carril en carril.
//   avnoderecha  coche lento (100 km/h) clavado en el izquierdo y otro rapido detras: no debe adelantar por la derecha.
//   avincorpora  flujo en la autovia (-TrafficScenarioRateMain=s por carril derecho) y coches que entran desde la via
//                de servicio (-TrafficScenarioRate=s): incorporacion por el carril de aceleracion.
//   avsat        anillo cerrado con -TrafficCars=N: caudal, velocidad e intervalos por carril en un detector.
//
// Rastreo por coche a 5 Hz en Saved/TrafficScenarios/<escenario>_<fecha>_coches.csv, cambios de carril en _carriles.csv
// y resumen con lineas AUTOVIA en el log.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficHighwayScenario.generated.h"

class ATrafficCar;
class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficHighwayScenario : public AActor
{
	GENERATED_BODY()

public:
	ATrafficHighwayScenario();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

private:
	struct FCarInfo
	{
		TWeakObjectPtr<ATrafficCar> Car;
		FString Name;
		FString Role;
		float SpawnTime = 0.f;
		// Cambio de carril en curso (para el registro).
		bool bChanging = false;
		float ChangeStart = 0.f;
		FString ChangeFrom, ChangeTo;
		float IndicatorSince = -1.f;
		int32 IndicatorSide = 0;
		float LastIndicatorOnSec = 0.f;
		int32 LaneChanges = 0;
	};

	struct FFeed
	{
		ASplineRoad* Lane = nullptr;
		float S = 0.f;
		float IntervalSec = 3.f;
		float NextTime = 0.f;
		float SpeedKmh = 100.f;
		FString Role;
	};

	ASplineRoad* FindLane(const FString& Label) const;
	ATrafficCar* SpawnCar(const FString& LaneLabel, float SCm, float SpeedKmh, const FString& CarRole, float MaxKmh = 0.f, bool bNoLaneChange = false);
	ATrafficCar* SpawnCarOn(ASplineRoad* Lane, float SCm, float SpeedKmh, const FString& CarRole, float MaxKmh, bool bNoLaneChange);
	void Setup();
	void TraceTick();
	void LaneChangeTick();
	void FeedTick();
	void DetectorTick();
	void OvertakeTick();
	void CameraTick();
	void Finish();
	/** avtunel: tunel de prueba (zona + tubo visible) sobre la recta mas larga del carril central. */
	void SetupTestTunnel();
	void TunnelTick();
	/** avrender: N coches de una sola clase en rejilla delante de una camara fija; mide render parados y moviendose. */
	void SetupRenderBench();
	void RenderBenchTick(float DeltaTime);
	static FString LaneLabel(const ASplineRoad* Lane);

	FString ScenarioName;
	/** Sin los registros de prueba (posicion de todos los coches 5 veces por segundo, detectores...): para conducir. */
	bool bQuiet = false;
	float DurationSec = 60.f;
	float LastTrailerLogTime = -10.f;
	float Elapsed = 0.f;
	bool bSetup = false;
	bool bFinished = false;
	float TraceTimer = 0.f;
	FRandomStream Rand;
	TArray<UClass*> Classes;

	TArray<FCarInfo> Cars;
	TArray<FFeed> Feeds;
	FString TraceCsv, ChangesCsv;
	FString OutBase;

	// Adelantamientos entre pares de coches (izquierda / derecha).
	TMap<FString, float> PairSide; // clave "A|B": signo de la posicion longitudinal de A respecto a B en la ultima muestra
	int32 PassLeft = 0, PassRight = 0;
	FString PassLog;

	// Detector (avsat, avincorpora): por carril, pasos, suma de velocidades e intervalos.
	struct FDetector
	{
		ASplineRoad* Lane = nullptr;
		float S = 0.f;
		int32 Count = 0;
		double SumKmh = 0.0;
		float LastPassTime = -1.f;
		TArray<float> Headways;
		TMap<const ATrafficCar*, float> PrevS;
	};
	TArray<FDetector> Detectors;
	float DetectorStart = 30.f;

	// Medida de render (avrender).
	TArray<TWeakObjectPtr<ATrafficCar>> RenderCars;
	TArray<FVector> RenderBase;
	FVector RenderCenter = FVector::ZeroVector, RenderDir = FVector::ForwardVector, RenderEye = FVector::ZeroVector;
	FString RenderClassName;
	int32 RenderPhase = -1;
	float RenderPhaseT = 0.f;

	// Tunel de prueba (avtunel).
	TWeakObjectPtr<class ATrafficTunnelZone> TestTunnel;
	FVector TunnelCenter = FVector::ZeroVector, TunnelDir = FVector::ForwardVector;
	float TunnelHalfLen = 0.f;
	float TunnelTimer = 0.f;
	int64 TunInsideN = 0, TunInsideOn = 0, TunOutsideN = 0, TunOutsideOn = 0, TunBeforeN = 0, TunBeforeOn = 0;
	FString TunnelCam;

	// Incorporaciones.
	int32 Merges = 0, MergeFailures = 0;
	TArray<float> MergeDistM, MergeKmh;
	FString MergeLog;
};
