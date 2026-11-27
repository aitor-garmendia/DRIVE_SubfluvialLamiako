// Escenarios pequenos y aislados del circuito de pruebas (CircuitoES), con rastreo por coche.
//
// Lanzamiento: -TrafficScenario=<nombre> [-TrafficScenarioClass=/Game/...BP_X.BP_X_C] [-TrafficScenarioQuit]
// (el poblador del circuito lo crea en lugar del trafico). Escenarios:
//   ceda1       un coche por el ramal con ceda del cruce en T, sin trafico
//   ceda2       ceda1 + dos coches por la via con prioridad llegando a la vez
//   cedacola    tres coches en cola en el ramal con ceda + trafico por la via con prioridad
//   glorieta1   un coche entra en la glorieta vacia por el oeste
//   glorieta2   glorieta1 + coches entrando antes por el este y el norte (circulan por el anillo)
//   glorieta3   tres coches por cada acceso de la glorieta a la vez
// Salida: Saved/TrafficScenarios/<nombre>_<fecha>.csv (una fila por coche cada 0,05 s) y lineas
// "ESCENARIO ..." en el log con las comprobaciones: paradas antes de la linea y donde, si se pasa de la
// linea, si retrocede, distancia minima a los demas coches (contacto si < 0).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficScenarioRunner.generated.h"

class ATrafficCar;
class ASplineRoad;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficScenarioRunner : public AActor
{
	GENERATED_BODY()

public:
	ATrafficScenarioRunner();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere, Category="Traffic|Scenario")
	FString ScenarioName = TEXT("ceda1");

private:
	struct FSpawnDef
	{
		const TCHAR* LaneLabel;
		float DistFromEndCm;
	};

	struct FTracked
	{
		TWeakObjectPtr<ATrafficCar> Car;
		FString Name;
		TWeakObjectPtr<ASplineRoad> StartLane;
		// Comprobaciones en el carril de partida (acceso con linea de ceda/stop)
		int32 Stops = 0;
		bool bStopped = false;
		float StopStartTime = -1.f;
		bool bStopCounted = false;
		bool bHasMoved = false;
		TArray<float> StopLineDists;     // distancia a la linea al detenerse (+ antes, - pasada)
		float MostPastWhileStopped = BIG_NUMBER;
		float CrossTime = -1.f;
		float MinKmhBeforeLine = BIG_NUMBER;
		float MinKmh = BIG_NUMBER;       // < 0: retrocede
		float MinGapToOthersCm = BIG_NUMBER;
		FString MinGapWith;
		float PermissionTime = -1.f;
		FString LastLaneName;
		TArray<FString> LaneHistory;
	};

	void SpawnScenario();
	void Sample();
	void Finish();
	ASplineRoad* FindLaneByLabel(const FString& Label) const;
	static float DistToLineCm(const ATrafficCar* Car, const ASplineRoad* Lane, float& OutDistToEnd);
	static FString LimitingTerm(const ATrafficCar* Car);

	// ---- Saturacion (escenarios "glorietasat" y "cedasat") ----
	// Alimenta los accesos a un ritmo fijo y retira los coches al salir: mide la glorieta o el cruce en T aislados
	// del circuito. En el cruce en T la via principal puede llevar otro ritmo (-TrafficScenarioRateMain=).
	struct FFeed
	{
		TWeakObjectPtr<ASplineRoad> Lane;
		FString Label;
		float Interval = 5.f;
		float NextSpawn = 0.f;
		int32 Spawned = 0;
		int32 Blocked = 0;
		int32 Entered = 0;
		FRandomStream Rand;
	};
	/** Intervalo hasta el siguiente coche de un acceso: exponencial desplazada (llegadas de Poisson, como en
	 *  microsimulacion) con media Interval y minimo 1,5 s; con -TrafficScenarioFixedRate, intervalo fijo. */
	float NextFeedHeadway(FFeed& F) const;
	bool bRandomArrivals = true;
	/** Coche dentro de la zona de conflicto: el anillo, o la caja del cruce en T (fuera del acceso, primeros 15 m). */
	bool IsInFeedConflictZone(const ATrafficCar* C) const;
	bool bTJunction = false;
	float FeedMainIntervalSec = 5.f;
	TMap<TWeakObjectPtr<ATrafficCar>, int32> FeedOrigin;
	void StartFeed();
	void FeedTick();
	void SatSnapshot();
	/** Rastreo por coche (5 Hz) de los coches en accesos y anillo: posicion, velocidad, pedales y que limita. */
	void FeedTrace();
	ATrafficCar* GetFeedCar(ASplineRoad* Lane, float S);

	bool bFeedMode = false;
	float FeedIntervalSec = 5.f;
	TArray<FFeed> Feeds;
	TArray<TWeakObjectPtr<ATrafficCar>> FeedActive;
	TArray<TWeakObjectPtr<ATrafficCar>> FeedFree;
	TSet<TWeakObjectPtr<ATrafficCar>> FeedEnteredRing;
	TMap<TWeakObjectPtr<ATrafficCar>, float> FeedSpawnTime;
	UClass* FeedClass = nullptr;
	TMap<TWeakObjectPtr<ATrafficCar>, float> FeedPrevDistToExit;
	int32 MissedExits = 0;
	int32 Entries = 0;
	int32 Exits = 0;
	int32 MaxRing = 0;
	float RingStoppedSec = 0.f;
	float SumTransitSec = 0.f;
	float SnapshotTimer = 0.f;
	float TraceTimer = 0.f;
	FString TraceCsv;

	TArray<FTracked> Tracked;
	FString Csv;
	FString OutFile;
	float Elapsed = 0.f;
	float SampleTimer = 0.f;
	float DurationSec = 40.f;
	bool bSpawned = false;
	bool bFinished = false;
	bool bQuit = false;
};
