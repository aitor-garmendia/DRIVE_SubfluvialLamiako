#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "TrafficCircuitPopulator.generated.h"

/** Entrada de trafico en el borde de una red abierta (p. ej. importada de OSM). */
USTRUCT(BlueprintType)
struct FTrafficCircuitSource
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	TObjectPtr<ASplineRoad> Lane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator", meta = (ClampMin = "0"))
	float VehPerHour = 100.f;
};

/**
 * Al empezar la partida reparte NumCars coches por los carriles (ASplineRoad) del nivel,
 * evitando anillos de glorieta, salidas de cruce/glorieta y el final de los accesos.
 * NumCars se puede cambiar por linea de comandos con -TrafficCars=N.
 */
UCLASS(meta = (DisplayName = "Traffic Circuit Populator"))
class DRIVE_TRAFFICRUNTIME_API ATrafficCircuitPopulator : public AActor
{
	GENERATED_BODY()

public:
	ATrafficCircuitPopulator();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator", meta = (ClampMin = "0", ClampMax = "2000"))
	int32 NumCars = 40;

	/** Separacion minima entre coches al generarlos (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator", meta = (ClampMin = "800"))
	float MinSpacingCm = 3500.f;

	/** No generar en los ultimos cm de un acceso a cruce o glorieta. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	float ApproachEndMarginCm = 6000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	ETrafficRoadSpeedProfile SpeedProfile = ETrafficRoadSpeedProfile::Road;

	/** Clases de coche (se eligen al azar). Vacio = las del proyecto de pruebas. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	TArray<TSoftClassPtr<ATrafficCar>> CarClasses;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	int32 RandomSeed = 1234;

	/** Retira y repone en otro punto los coches volcados o sacados de su carril (parados lejos de el) durante
	 *  mas de RecoverAfterSec: en el circuito de pruebas un choque no debe paralizar la red. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	bool bRecoverCrashedCars = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator", meta = (ClampMin = "1"))
	float RecoverAfterSec = 8.f;

	/** Red abierta: entradas en el borde con su caudal (llegadas de Poisson). Los coches que llegan a un carril sin
	 *  continuacion (salidas, fondos de saco) vuelven al pool y se reutilizan aqui. -TrafficSourceScale=F escala los
	 *  caudales. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator")
	TArray<FTrafficCircuitSource> Sources;

	/** Coches como maximo con entradas (incluido el reparto inicial). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Populator", meta = (ClampMin = "0"))
	int32 MaxOpenNetworkCars = 500;

	UFUNCTION(BlueprintCallable, Category = "Traffic|Populator")
	void Populate();
	/** Nadie ocupa ese punto del carril, vaya por el carril que vaya: en bifurcaciones y cruces hay carriles uno encima de otro. */
	bool IsSpotFree(const ASplineRoad* Road, float S, float FrontCm, float BackCm, const ATrafficCar* Ignore = nullptr) const;
	int32 PopulateRetries = 0;
	/** traffic.Informe N: cada N segundos, coches parados mas de 15 s (y por que), coches encima de otros y recolocados. */
	void LogReport();
	TMap<TWeakObjectPtr<ATrafficCar>, float> StoppedSince;
	float NextReportSec = 0.f;

protected:
	virtual void BeginPlay() override;

private:
	FTimerHandle StartTimer;
	FTimerHandle DiagTimer;
	FTimerHandle RecoverTimer;
	TMap<TWeakObjectPtr<ATrafficCar>, float> BadSince;
	/** Coches que se caen al vacio (CAIDO en el log): ultima posicion buena y desde cuando caen; RETIRADO al quitarlos. */
	TMap<TWeakObjectPtr<ATrafficCar>, FVector> LastGoodLocation;
	TMap<TWeakObjectPtr<ATrafficCar>, float> FallenCars;
	static constexpr float FallenAfterSec = 3.f;
	static constexpr float FallenBelowLaneCm = 800.f;
	/** Mueve el coche a un hueco libre de un carril normal elegido al azar. */
	bool PlaceInFreeLane(ATrafficCar* Car, float* OutS = nullptr);
	int32 RecoveredCount = 0;
	void RecoverCrashedCars();
	FTimerHandle ShotTimer;
	TArray<FTransform> ShotViews;
	int32 ShotIndex = 0;
	double QuitAtSec = -1.0;
	int32 DiagTick = 0;
	TSet<TWeakObjectPtr<ATrafficCar>> TiltLogged;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UClass>> ResolvedClasses;
	TArray<TWeakObjectPtr<ATrafficCar>> OwnedCars;
	TArray<double> SourceNextTime;
	float SourceScale = 1.f;
	int32 SourceSpawned = 0;
	FTimerHandle SourceTimer;
	bool ResolveClasses();
	ATrafficCar* SpawnOrReuseCar(const FTransform& T, FRandomStream& Rng);
	void FeedSources();

	/** -TrafficCircuitDiag: estadisticas cada 5 s en el log (LogTrafficPopulator). */
	void LogDiagnostics();

	/** -TrafficViews="x,y,z,pitch,yaw;..." (cm, grados): capturas HighResShot desde cada vista. */
	void TakeNextShot();

	/** -TrafficVideo="x,y,z,pitch,yaw" [-TrafficVideoFps=5 -TrafficVideoStart=30 -TrafficVideoSec=300
	 *  -TrafficVideoFoco="x,y,radio"]: camara fija y una captura cada 1/fps s; en cada una, al log (VIDEO) el estado de
	 *  los coches a menos de radio del foco, para cruzar las imagenes con lo que decide cada coche. */
	FTimerHandle VideoTimer;
	FTransform VideoView;
	FVector VideoFocus = FVector::ZeroVector;
	float VideoFocusRadiusCm = 3000.f;
	double VideoEndSec = 0.0;
	int32 VideoFrame = 0;
	bool bVideoPlaced = false;
	void TakeVideoFrame();

	/** -TrafficTraza="x,y,radio" (cm): cada 0,2 s, al log (TRAZA) el estado de los coches de esa zona, sin capturas. */
	FTimerHandle TraceTimer;
	FVector TraceFocus = FVector::ZeroVector;
	float TraceRadiusCm = 0.f;
	void LogTrace();
	/** -TrafficPerf="x,y,z,pitch,yaw;..." [-TrafficPerfStart=20 -TrafficPerfSalir]: en cada vista espera 6 s, mide 8 s
	 *  (linea PERF: fps, tiempos de juego, render y GPU) y saca una captura. */
	FTimerHandle PerfTimer;
	TArray<FTransform> PerfViews;
	TArray<double> PerfFrameMs;
	FVector4 PerfSums = FVector4(0.0, 0.0, 0.0, 0.0);
	int32 PerfIndex = 0;
	double PerfViewStart = -1.0;
	double PerfLast = 0.0;
	void PerfTick();
	FString DescribeCarsAround(const FVector& Focus, float RadiusCm) const;
};
