#include "Subsystems/TrafficVehicleRegistrySubsystem.h"

#include "Subsystems/TrafficSettings.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"

CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);

DECLARE_CYCLE_STAT(TEXT("Traffic Registry RebuildBuckets"), STAT_TrafficRegistryRebuild, STATGROUP_Game);
DECLARE_CYCLE_STAT(TEXT("Traffic Registry UpdateLOD"), STAT_TrafficRegistryLOD, STATGROUP_Game);

// -1 = usar UTrafficSettings, 0 = forzar desactivado, 1 = forzar activado
static TAutoConsoleVariable<int32> CVarTrafficLODEnable(
	TEXT("traffic.LOD.Enable"),
	-1,
	TEXT("LOD de simulacion de trafico. -1 = segun Project Settings, 0 = todo con fisica, 1 = activado."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficLODForceKinematic(
	TEXT("traffic.LOD.ForceKinematic"),
	0,
	TEXT("1 = fuerza todos los coches a modo cinematico (para depurar el modelo cinematico)."),
	ECVF_Cheat);

// Insights, Subfluvial 2026-12-05: con ~350 coches en modo simple, cada uno se movia (y arrastraba sus 5 piezas) y
// pensaba en cada fotograma, aunque estuviera a km o detras de la camara: ~4 ms entre recolocar piezas y lanzar ticks.
// Lejos y sin verse, el coche se actualiza a menos hercios (el motor le pasa el tiempo acumulado, asi que avanza igual).
// Medido 2026-12-05 (Subfluvial, 326 coches, trazas sin/con/sin con stat namedevents activado antes): hilo de juego
// 23,6 -> 19,8 ms, ticks de coche 320 -> 194 por fotograma; 14 min sin coches caidos ni recolocados.
static TAutoConsoleVariable<int32> CVarTrafficFarTick(
	TEXT("traffic.LOD.TickLejos"), 1,
	TEXT("1: los coches en modo simple que no se ven se actualizan menos veces por segundo (segun distancia). 0: cada fotograma."),
	ECVF_Default);
static TAutoConsoleVariable<float> CVarTrafficFarTickNearM(
	TEXT("traffic.LOD.TickLejosDesdeM"), 250.f,
	TEXT("Distancia (m) a partir de la cual un coche simple que no se ve pasa a 20 Hz."), ECVF_Default);
static TAutoConsoleVariable<float> CVarTrafficFarTickFarM(
	TEXT("traffic.LOD.TickLejosMuyLejosM"), 1000.f,
	TEXT("Distancia (m) a partir de la cual pasa a 10 Hz."), ECVF_Default);

namespace
{
	// A menos hercios solo en mitad de un carril: con 10 Hz un coche avanza ~2 m por paso y se saltaba los conectores de
	// 1,5 m (entrada a Eje31D_T0 desde Eje120D_M1/M2, 2026-12-05: coches atravesados que habia que recolocar). Cerca del
	// final del carril, cambiando de carril o incorporandose, cada fotograma.
	// Carril marcado "Sin fisica" (o se va a entrar en uno en menos de 40 m): el coche va en modo simple.
	bool WantsNoPhysics(const ATrafficCar* Car)
	{
		const ASplineRoad* Lane = Car->SplineActor;
		if (!Lane || !Lane->Spline)
		{
			return false;
		}
		if (Lane->bNoPhysicsTraffic || (Lane->MergeTargetLane && Lane->MergeTargetLane->bNoPhysicsTraffic))
		{
			return true;
		}
		const float Left = Lane->Spline->GetSplineLength() - Car->GetCachedDistanceAlongSpline(Lane->Spline);
		if (Left < 4000.f)
		{
			for (const ASplineRoad* Nx : Lane->NextRoads)
			{
				if (Nx && Nx->bNoPhysicsTraffic)
				{
					return true;
				}
			}
		}
		return false;
	}

	bool CanTickSlowly(const ATrafficCar* Car)
	{
		const ASplineRoad* Lane = Car->SplineActor;
		if (!Lane || !Lane->Spline || Lane->bIsForcedMergeLane || Car->LaneChangeState != ELaneChangeState::None)
		{
			return false;
		}
		const float Left = Lane->Spline->GetSplineLength() - Car->GetCachedDistanceAlongSpline(Lane->Spline);
		return Left > 3000.f + FMath::Max(0.f, Car->GetForwardSpeedCmps()) * 1.f;
	}
}

UTrafficVehicleRegistrySubsystem* UTrafficVehicleRegistrySubsystem::Get(const UObject* WorldContext)
{
	const UWorld* World = WorldContext ? WorldContext->GetWorld() : nullptr;
	return World ? World->GetSubsystem<UTrafficVehicleRegistrySubsystem>() : nullptr;
}

bool UTrafficVehicleRegistrySubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTrafficVehicleRegistrySubsystem::Deinitialize()
{
	AllCars.Reset();
	IndexByCar.Reset();
	ActiveCars.Reset();
	LaneActivityCars.Reset();
	ForcedMergeLaneCars.Reset();
	IntersectionApproachCars.Reset();
	CarsByLane.Reset();
	Super::Deinitialize();
}

TStatId UTrafficVehicleRegistrySubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficVehicleRegistrySubsystem, STATGROUP_Tickables);
}

void UTrafficVehicleRegistrySubsystem::RegisterCar(ATrafficCar* Car)
{
	if (!Car || IndexByCar.Contains(Car))
	{
		return;
	}

	// No se invalidan los buckets: el coche entra en ellos en la siguiente reconstruccion
	// (como mucho un frame). Asi nunca se reconstruyen mientras alguien los recorre.
	IndexByCar.Add(Car, AllCars.Add(Car));
}

void UTrafficVehicleRegistrySubsystem::UnregisterCar(ATrafficCar* Car)
{
	int32 Index = INDEX_NONE;
	if (!Car || !IndexByCar.RemoveAndCopyValue(Car, Index))
	{
		return;
	}

	AllCars.RemoveAtSwap(Index, EAllowShrinking::No);
	if (AllCars.IsValidIndex(Index))
	{
		IndexByCar.Add(AllCars[Index], Index);
	}

	// Los buckets guardan punteros crudos: invalidarlos para no exponer un coche destruido.
	ActiveCars.Reset();
	LaneActivityCars.Reset();
	ForcedMergeLaneCars.Reset();
	IntersectionApproachCars.Reset();
	CarsByLane.Reset();
	MarkBucketsDirty();
}

void UTrafficVehicleRegistrySubsystem::NotifyLaneActivity(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	EnsureBuckets();
	LaneActivityCars.AddUnique(Car);
}

bool UTrafficVehicleRegistrySubsystem::MarkVisited(ATrafficCar* Car, uint32 Stamp)
{
	if (!Car || Car->RegistryVisitStamp == Stamp)
	{
		return false;
	}

	Car->RegistryVisitStamp = Stamp;
	return true;
}

void UTrafficVehicleRegistrySubsystem::EnsureSpatialGrid()
{
	if (SpatialGridFrame == GFrameCounter)
	{
		return;
	}
	SpatialGridFrame = GFrameCounter;
	for (TPair<FIntPoint, TArray<ATrafficCar*>>& Cell : SpatialGrid)
	{
		Cell.Value.Reset();
	}
	for (ATrafficCar* Car : GetActiveCars())
	{
		if (!IsValid(Car))
		{
			continue;
		}
		const FVector L = Car->GetActorLocation();
		const FIntPoint Key(FMath::FloorToInt(L.X / SpatialCellCm), FMath::FloorToInt(L.Y / SpatialCellCm));
		SpatialGrid.FindOrAdd(Key).Add(Car);
	}
}

void UTrafficVehicleRegistrySubsystem::QueryCarsInRadius(const FVector& Center, float RadiusCm, TArray<ATrafficCar*>& OutCars)
{
	OutCars.Reset();
	EnsureSpatialGrid();
	const int32 X0 = FMath::FloorToInt((Center.X - RadiusCm) / SpatialCellCm);
	const int32 X1 = FMath::FloorToInt((Center.X + RadiusCm) / SpatialCellCm);
	const int32 Y0 = FMath::FloorToInt((Center.Y - RadiusCm) / SpatialCellCm);
	const int32 Y1 = FMath::FloorToInt((Center.Y + RadiusCm) / SpatialCellCm);
	const float R2 = RadiusCm * RadiusCm;
	for (int32 X = X0; X <= X1; ++X)
	{
		for (int32 Y = Y0; Y <= Y1; ++Y)
		{
			if (const TArray<ATrafficCar*>* Cell = SpatialGrid.Find(FIntPoint(X, Y)))
			{
				for (ATrafficCar* Car : *Cell)
				{
					if (IsValid(Car) && FVector::DistSquared2D(Car->GetActorLocation(), Center) <= R2)
					{
						OutCars.Add(Car);
					}
				}
			}
		}
	}
}

void UTrafficVehicleRegistrySubsystem::EnsureBuckets()
{
	if (BucketsFrame != GFrameCounter)
	{
		RebuildBuckets();
	}
}

void UTrafficVehicleRegistrySubsystem::RebuildBuckets()
{
	SCOPE_CYCLE_COUNTER(STAT_TrafficRegistryRebuild);

	BucketsFrame = GFrameCounter;

	ActiveCars.Reset();
	LaneActivityCars.Reset();
	ForcedMergeLaneCars.Reset();
	IntersectionApproachCars.Reset();

	// Reutilizar los arrays del mapa para no reasignar memoria cada frame.
	for (TPair<const ASplineRoad*, TArray<ATrafficCar*>>& Pair : CarsByLane)
	{
		Pair.Value.Reset();
	}

	for (ATrafficCar* Car : AllCars)
	{
		if (!IsValid(Car) || !Car->IsPoolActive())
		{
			continue;
		}

		ActiveCars.Add(Car);

		const ASplineRoad* Lane = Car->SplineActor;
		if (Lane)
		{
			CarsByLane.FindOrAdd(Lane).Add(Car);

			if (Lane->bIsForcedMergeLane)
			{
				ForcedMergeLaneCars.Add(Car);
			}

			if (Lane->bIsIntersectionApproach)
			{
				IntersectionApproachCars.Add(Car);
			}
		}

		if (Car->HasLaneActivity())
		{
			LaneActivityCars.Add(Car);
		}
	}
}

const TArray<ATrafficCar*>& UTrafficVehicleRegistrySubsystem::GetActiveCars()
{
	EnsureBuckets();
	return ActiveCars;
}

const TArray<ATrafficCar*>& UTrafficVehicleRegistrySubsystem::GetCarsOnLane(const ASplineRoad* Lane)
{
	EnsureBuckets();

	static const TArray<ATrafficCar*> Empty;
	const TArray<ATrafficCar*>* Found = Lane ? CarsByLane.Find(Lane) : nullptr;
	return Found ? *Found : Empty;
}

const TArray<ATrafficCar*>& UTrafficVehicleRegistrySubsystem::GetLaneActivityCars()
{
	EnsureBuckets();
	return LaneActivityCars;
}

const TArray<ATrafficCar*>& UTrafficVehicleRegistrySubsystem::GetCarsOnForcedMergeLanes()
{
	EnsureBuckets();
	return ForcedMergeLaneCars;
}

const TArray<ATrafficCar*>& UTrafficVehicleRegistrySubsystem::GetCarsOnIntersectionApproaches()
{
	EnsureBuckets();
	return IntersectionApproachCars;
}

// ===================== LOD =====================

void UTrafficVehicleRegistrySubsystem::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, RegistryTick);
	LODTimer -= DeltaTime;
	if (LODTimer > 0.f)
	{
		return;
	}

	const UTrafficSettings* Settings = UTrafficSettings::Get();
	LODTimer = Settings ? Settings->LODUpdateIntervalSec : 0.25f;

	UpdateSimulationLOD();
}

void UTrafficVehicleRegistrySubsystem::GatherViewPoints(TArray<FVector, TInlineAllocator<4>>& OutPoints) const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		const APlayerController* PC = It->Get();
		if (!PC || !PC->IsLocalController())
		{
			continue;
		}

		if (PC->PlayerCameraManager)
		{
			OutPoints.Add(PC->PlayerCameraManager->GetCameraLocation());
		}
		else if (const APawn* Pawn = PC->GetPawn())
		{
			OutPoints.Add(Pawn->GetActorLocation());
		}
	}
}

void UTrafficVehicleRegistrySubsystem::UpdateSimulationLOD()
{
	SCOPE_CYCLE_COUNTER(STAT_TrafficRegistryLOD);

	const UTrafficSettings* Settings = UTrafficSettings::Get();

	const int32 EnableOverride = CVarTrafficLODEnable.GetValueOnGameThread();
	const bool bEnabled =
		EnableOverride >= 0 ? (EnableOverride != 0) : (Settings && Settings->bEnableSimulationLOD);

	const bool bForceKinematic = CVarTrafficLODForceKinematic.GetValueOnGameThread() != 0;

	TArray<FVector, TInlineAllocator<4>> ViewPoints;
	GatherViewPoints(ViewPoints);

	const float EnterDist = Settings ? Settings->KinematicEnterDistanceCm : 12000.f;
	const float ExitDist = FMath::Min(EnterDist, Settings ? Settings->KinematicExitDistanceCm : 9000.f);
	const float EnterDistSq = FMath::Square(EnterDist);
	const float ExitDistSq = FMath::Square(ExitDist);
	const int32 MaxSwitches = Settings ? FMath::Max(1, Settings->MaxLODSwitchesPerUpdate) : 16;

	int32 Switches = 0;
	NumKinematic = 0;
	NumPhysics = 0;

	const bool bFarTick = CVarTrafficFarTick.GetValueOnGameThread() != 0;
	const float FarTickNearSq = FMath::Square(CVarTrafficFarTickNearM.GetValueOnGameThread() * 100.f);
	const float FarTickFarSq = FMath::Square(CVarTrafficFarTickFarM.GetValueOnGameThread() * 100.f);

	for (ATrafficCar* Car : GetActiveCars())
	{
		if (!IsValid(Car))
		{
			continue;
		}

		bool bWantKinematic = Car->IsKinematicLOD();
		float MinDistSq = BIG_NUMBER;
		{
			const FVector CarLoc = Car->GetActorLocation();
			for (const FVector& P : ViewPoints)
			{
				MinDistSq = FMath::Min(MinDistSq, FVector::DistSquared(CarLoc, P));
			}
		}

		const bool bNoPhysicsZone = bEnabled && !Car->bNeverUseKinematicLOD && !Car->IsPlayerControlled() && WantsNoPhysics(Car);
		if (!bEnabled || Car->bNeverUseKinematicLOD)
		{
			bWantKinematic = false;
		}
		else if (bNoPhysicsZone)
		{
			bWantKinematic = true;
		}
		else if (bForceKinematic)
		{
			bWantKinematic = true;
		}
		else if (ViewPoints.Num() == 0)
		{
			// Sin jugador (p.ej. Simulate en editor): todo con fisica, comportamiento original.
			bWantKinematic = false;
		}
		else
		{
			if (Car->IsKinematicLOD())
			{
				bWantKinematic = MinDistSq > ExitDistSq;
			}
			else
			{
				bWantKinematic = MinDistSq > EnterDistSq;
			}
		}

		// Volver a fisica es prioritario (el coche se acerca al jugador): no se limita.
		const bool bIsSwitchToPhysics = Car->IsKinematicLOD() && !bWantKinematic;

		// Entrar en un carril "Sin fisica" tampoco espera turno: si no, llegaba al escalon con fisica.
		if (bWantKinematic != Car->IsKinematicLOD() && (bIsSwitchToPhysics || bNoPhysicsZone || Switches < MaxSwitches))
		{
			Car->SetKinematicLOD(bWantKinematic);
			++Switches;
		}

		// Frecuencia de actualizacion: cada fotograma con fisica, cerca o a la vista; menos lejos y sin verse.
		float Interval = 0.f;
		if (bFarTick && Car->IsKinematicLOD() && ViewPoints.Num() > 0 && !Car->IsPlayerControlled()
			&& MinDistSq > FarTickNearSq && !Car->WasRecentlyRendered(0.3f) && CanTickSlowly(Car))
		{
			Interval = MinDistSq > FarTickFarSq ? 0.1f : 0.05f;
		}
		const float Current = Car->GetActorTickInterval();
		if (Interval <= 0.f ? Current > 0.f : (Current <= 0.f || FMath::Abs(Current - Interval) > 0.02f))
		{
			// Con un poco de dispersion, para que no se actualicen todos en el mismo fotograma.
			Car->SetActorTickInterval(Interval > 0.f ? Interval * FMath::FRandRange(0.85f, 1.15f) : 0.f);
		}

		if (Car->IsKinematicLOD())
		{
			++NumKinematic;
		}
		else
		{
			++NumPhysics;
		}
	}
}
