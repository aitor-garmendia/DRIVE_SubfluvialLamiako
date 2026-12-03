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

	for (ATrafficCar* Car : GetActiveCars())
	{
		if (!IsValid(Car))
		{
			continue;
		}

		bool bWantKinematic = Car->IsKinematicLOD();

		if (!bEnabled || Car->bNeverUseKinematicLOD)
		{
			bWantKinematic = false;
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
			const FVector CarLoc = Car->GetActorLocation();
			float MinDistSq = BIG_NUMBER;
			for (const FVector& P : ViewPoints)
			{
				MinDistSq = FMath::Min(MinDistSq, FVector::DistSquared(CarLoc, P));
			}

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

		if (bWantKinematic != Car->IsKinematicLOD() && (bIsSwitchToPhysics || Switches < MaxSwitches))
		{
			Car->SetKinematicLOD(bWantKinematic);
			++Switches;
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
