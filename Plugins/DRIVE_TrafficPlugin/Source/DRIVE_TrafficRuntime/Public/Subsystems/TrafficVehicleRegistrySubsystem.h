#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficVehicleRegistrySubsystem.generated.h"

class ATrafficCar;
class ASplineRoad;

/**
 * Registro central de vehiculos de trafico del mundo.
 *
 * Sustituye a UGameplayStatics::GetAllActorsOfClass(ATrafficCar) en las rutas calientes.
 * Mantiene todos los ATrafficCar vivos y, de forma perezosa una vez por frame, construye
 * "buckets" (cubos) solo con los coches activos del pool:
 *   - por carril (SplineActor actual),
 *   - coches con actividad de cambio de carril / incorporacion,
 *   - coches en carriles de incorporacion forzada,
 *   - coches en accesos a interseccion.
 *
 * Las consultas siguen aplicando sus filtros "en vivo" sobre el otro coche, asi que los
 * buckets solo tienen que ser un superconjunto correcto. La pertenencia a un bucket tiene,
 * como mucho, un frame de retraso; los cambios de estado criticos (empezar un cambio de
 * carril, conceder una reserva de incorporacion) llaman a NotifyLaneActivity() para entrar
 * al instante en el bucket de actividad.
 *
 * Ademas, gestiona el LOD de simulacion (fisica Chaos completa cerca del jugador,
 * movimiento cinematico lejos), ver UpdateSimulationLOD().
 */
UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficVehicleRegistrySubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	static UTrafficVehicleRegistrySubsystem* Get(const UObject* WorldContext);

	virtual void Deinitialize() override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	// FTickableGameObject
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	void RegisterCar(ATrafficCar* Car);
	void UnregisterCar(ATrafficCar* Car);

	/** Fuerza que el coche aparezca ya en el bucket de actividad de cambio de carril este frame. */
	void NotifyLaneActivity(ATrafficCar* Car);

	/** Fuerza reconstruir los buckets en la siguiente consulta (p.ej. tras activar/desactivar del pool). */
	void MarkBucketsDirty() { BucketsFrame = MAX_uint64; }

	/** Todos los coches registrados (activos o no en el pool). */
	const TArray<TObjectPtr<ATrafficCar>>& GetAllCars() const { return AllCars; }

	/** Coches activos del pool. */
	const TArray<ATrafficCar*>& GetActiveCars();

	/** Coches activos cuyo SplineActor era Lane al construir los buckets de este frame. */
	const TArray<ATrafficCar*>& GetCarsOnLane(const ASplineRoad* Lane);

	/** Coches activos cambiando de carril, esperando incorporacion o con reservas. */
	const TArray<ATrafficCar*>& GetLaneActivityCars();

	/** Coches activos en carriles bIsForcedMergeLane. */
	const TArray<ATrafficCar*>& GetCarsOnForcedMergeLanes();

	/** Coches activos en carriles bIsIntersectionApproach. */
	const TArray<ATrafficCar*>& GetCarsOnIntersectionApproaches();

	/** Coches activos (fisica) a menos de RadiusCm de Center en el plano XY. Rejilla espacial reconstruida una
	 *  vez por frame (la usa el sensor frontal de los coches). OutCars se vacia antes. */
	void QueryCarsInRadius(const FVector& Center, float RadiusCm, TArray<ATrafficCar*>& OutCars);

	/**
	 * Recorre sin duplicados los coches que pueden afectar a Lane: los que estan en el carril
	 * mas los que tienen actividad de cambio de carril. Fn(ATrafficCar*) -> bool: devolver false
	 * para cortar la iteracion. No reentrante.
	 */
	template<typename FuncType>
	void ForEachCarAffectingLane(const ASplineRoad* Lane, FuncType&& Fn)
	{
		const uint32 Stamp = ++VisitStampCounter;

		for (ATrafficCar* Car : GetCarsOnLane(Lane))
		{
			if (!MarkVisited(Car, Stamp)) continue;
			if (!Fn(Car)) return;
		}

		for (ATrafficCar* Car : GetLaneActivityCars())
		{
			if (!MarkVisited(Car, Stamp)) continue;
			if (!Fn(Car)) return;
		}
	}

	// ===================== LOD DE SIMULACION =====================
	// Parametros en Project Settings > Plugins > DRIVE Traffic (UTrafficSettings).

	/** Estadisticas (para depuracion / HUD). */
	UFUNCTION(BlueprintPure, Category = "Traffic|LOD")
	int32 GetNumKinematicCars() const { return NumKinematic; }

	UFUNCTION(BlueprintPure, Category = "Traffic|LOD")
	int32 GetNumPhysicsCars() const { return NumPhysics; }

	/** Fuerza reevaluar el LOD de todos los coches en el siguiente tick. */
	void RequestLODUpdate() { LODTimer = 0.f; }

private:
	void EnsureBuckets();
	void RebuildBuckets();
	void UpdateSimulationLOD();
	void GatherViewPoints(TArray<FVector, TInlineAllocator<4>>& OutPoints) const;
	static bool MarkVisited(ATrafficCar* Car, uint32 Stamp);

	UPROPERTY(Transient)
	TArray<TObjectPtr<ATrafficCar>> AllCars;

	TMap<const ATrafficCar*, int32> IndexByCar;

	// Buckets: no son UPROPERTY porque se reconstruyen cada frame y UnregisterCar marca dirty.
	TArray<ATrafficCar*> ActiveCars;
	TArray<ATrafficCar*> LaneActivityCars;
	TArray<ATrafficCar*> ForcedMergeLaneCars;
	TArray<ATrafficCar*> IntersectionApproachCars;
	TMap<const ASplineRoad*, TArray<ATrafficCar*>> CarsByLane;

	uint64 BucketsFrame = MAX_uint64;

	// Rejilla espacial (celdas de SpatialCellCm) de los coches activos, por frame.
	void EnsureSpatialGrid();
	TMap<FIntPoint, TArray<ATrafficCar*>> SpatialGrid;
	uint64 SpatialGridFrame = MAX_uint64;
	static constexpr float SpatialCellCm = 2500.f;
	uint32 VisitStampCounter = 0;

	float LODTimer = 0.f;
	int32 NumKinematic = 0;
	int32 NumPhysics = 0;
};
