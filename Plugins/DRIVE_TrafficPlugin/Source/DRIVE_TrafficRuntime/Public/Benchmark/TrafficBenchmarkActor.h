#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficBenchmarkActor.generated.h"

/**
 * Coloca este actor en un nivel (p.ej. TrafficSystem/Benchmark/TrafficBenchmarkMap) y dale a Play:
 * genera la autovia de pruebas y lanza traffic.Benchmark con los parametros de abajo.
 */
UCLASS(meta = (DisplayName = "Traffic Benchmark"))
class DRIVE_TRAFFICRUNTIME_API ATrafficBenchmarkActor : public AActor
{
	GENERATED_BODY()

public:
	ATrafficBenchmarkActor();

	/** Numero de coches a generar. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark", meta = (ClampMin = "1", ClampMax = "5000"))
	int32 NumCars = 200;

	/** Segundos de calentamiento antes de medir cada fase. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark", meta = (ClampMin = "0"))
	float WarmupSec = 12.f;

	/** Segundos de medicion por fase. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark", meta = (ClampMin = "1"))
	float DurationSec = 20.f;

	/** Lanzar el benchmark automaticamente en BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark")
	bool bAutoStart = true;

	/** Solo generar la autovia y los coches y dejarlos circular, sin fases ni medicion.
	 *  Tambien se activa con -TrafficPlay en la linea de comandos (y -TrafficCars=N). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark")
	bool bPlayOnly = false;

	/** Cerrar el juego al terminar (util desde linea de comandos). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Benchmark")
	bool bQuitWhenDone = false;

	UFUNCTION(BlueprintCallable, Category = "Benchmark")
	void StartBenchmark();

protected:
	virtual void BeginPlay() override;
};
