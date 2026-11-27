#include "Objects/TrafficInitialSeeder.h"

#include "Objects/SplineRoad.h"
#include "Objects/TrafficPoolManager.h"
#include "Objects/TrafficCar.h"

#include "Components/SplineComponent.h"
#include "Components/VehicleListComponent.h"
#include "Kismet/GameplayStatics.h"
#include "Engine/World.h"
#include "TimerManager.h"

ATrafficInitialSeeder::ATrafficInitialSeeder()
{
	PrimaryActorTick.bCanEverTick = false;
}

void ATrafficInitialSeeder::BeginPlay()
{
	Super::BeginPlay();

	if (!bSeedOnBeginPlay || !GetWorld())
	{
		return;
	}

	const float SafeDelay = FMath::Max(0.f, InitialDelaySec);

	GetWorld()->GetTimerManager().SetTimer(
		InitialSeedTimerHandle,
		this,
		&ATrafficInitialSeeder::SeedInitialTraffic,
		SafeDelay,
		false
	);
}

bool ATrafficInitialSeeder::ResolvePoolManager()
{
	if (PoolManagerRef)
	{
		return true;
	}

	if (!bAutoFindPoolManager || !GetWorld())
	{
		return false;
	}

	PoolManagerRef = Cast<ATrafficPoolManager>(
		UGameplayStatics::GetActorOfClass(
			GetWorld(),
			ATrafficPoolManager::StaticClass()
		)
	);

	return PoolManagerRef != nullptr;
}

void ATrafficInitialSeeder::SeedInitialTraffic()
{
	if (!ResolvePoolManager())
	{
		if (bLogInitialSeeder)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[TrafficInitialSeeder] No se ha encontrado TrafficPoolManager."));
		}

		return;
	}

	if (LaneSeedConfigs.Num() == 0)
	{
		if (bLogInitialSeeder)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[TrafficInitialSeeder] LaneSeedConfigs está vacío."));
		}

		return;
	}

	int32 TotalSpawned = 0;

	for (const FTrafficInitialLaneSeedConfig& LaneConfig : LaneSeedConfigs)
	{
		const int32 BeforeActive = PoolManagerRef->GetActiveCount();

		SeedLane(LaneConfig);

		const int32 AfterActive = PoolManagerRef->GetActiveCount();
		TotalSpawned += FMath::Max(0, AfterActive - BeforeActive);
	}

	if (bLogInitialSeeder)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[TrafficInitialSeeder] Tráfico inicial generado. TotalSpawned=%d"),
			TotalSpawned);
	}
}

bool ATrafficInitialSeeder::IsInitialVehicleClassAllowedOnLane(
	TSubclassOf<ATrafficCar> CarClass,
	const ASplineRoad* Lane) const
{
	if (!CarClass || !Lane)
	{
		return false;
	}

	const ATrafficCar* DefaultCar = CarClass->GetDefaultObject<ATrafficCar>();
	if (!DefaultCar)
	{
		return false;
	}

	const bool bLaneIsLeft =
		Lane->LaneSide == ETrafficLaneSide::LeftMost;

	const bool bHeavy =
		DefaultCar->IsHeavyVehicle();

	if (bBlockHeavyVehiclesOnLeftLane && bLaneIsLeft && bHeavy)
	{
		if (bLogBlockedHeavyInitialSpawn)
		{
			UE_LOG(LogTemp, Log,
				TEXT("[TrafficInitialSeeder] Heavy initial spawn blocked on left lane | Lane=%s | Class=%s"),
				*GetNameSafe(Lane),
				*GetNameSafe(CarClass));
		}

		return false;
	}

	return true;
}

void ATrafficInitialSeeder::SetSpawnWeights(const TArray<TSubclassOf<ATrafficCar>>& CarClasses, const TArray<int32>& NewWeights)
{
	CarSpawnWeightsMap.Empty();

    int32 NumElements = FMath::Min(CarClasses.Num(), NewWeights.Num());
    for (int32 i = 0; i < NumElements; i++)
    {
        if (CarClasses[i] != nullptr)
            CarSpawnWeightsMap.Add(CarClasses[i], NewWeights[i]);
    }
}

TSubclassOf<ATrafficCar> ATrafficInitialSeeder::ChooseInitialVehicleClassForLane(const ASplineRoad* Lane) const
{
	if (!PoolManagerRef || !Lane)
	{
		return nullptr;
	}

	TArray<TSubclassOf<ATrafficCar>> CandidateClasses;
	TArray<int32> CandidateWeights;

	int32 TotalWeight = 0;

	for (const FTrafficPoolConfig& Config : PoolManagerRef->PoolConfigs)
	{
		if (!Config.CarClass)
		{
			continue;
		}

		if (!IsInitialVehicleClassAllowedOnLane(Config.CarClass, Lane))
		{
			continue;
		}

		const int32 AvailableCount =
			PoolManagerRef->GetAvailableCountByClass(Config.CarClass);

		if (AvailableCount <= 0)
		{
			continue;
		}
		
		const int32* CarWeight = CarSpawnWeightsMap.Find(Config.CarClass);
		if (!CarWeight)
			continue;
		int weight = *CarWeight;
		if (weight <= 0)
			continue;

		CandidateClasses.Add(Config.CarClass);
		CandidateWeights.Add(weight);
		TotalWeight += weight;
	}

	if (CandidateClasses.Num() == 0 || TotalWeight <= 0)
	{
		return nullptr;
	}

	const int32 RandomValue = FMath::RandRange(1, TotalWeight);
	int32 Accumulated = 0;

	for (int32 i = 0; i < CandidateClasses.Num(); ++i)
	{
		Accumulated += CandidateWeights[i];

		if (RandomValue <= Accumulated)
		{
			return CandidateClasses[i];
		}
	}

	return CandidateClasses.Last();
}

void ATrafficInitialSeeder::SeedLane(const FTrafficInitialLaneSeedConfig& LaneConfig)
{
	ASplineRoad* Lane = LaneConfig.Lane;

	if (!Lane || !Lane->Spline)
	{
		if (bLogInitialSeeder)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[TrafficInitialSeeder] Lane inválido."));
		}

		return;
	}

	if (LaneConfig.CarsToSpawn <= 0)
	{
		return;
	}

	const float LaneLength = Lane->Spline->GetSplineLength();

	const float UsableStart = FMath::Clamp(LaneConfig.StartOffsetCm, 0.f, LaneLength);
	const float UsableEnd = FMath::Clamp(LaneLength - LaneConfig.EndOffsetCm, 0.f, LaneLength);

	if (UsableEnd <= UsableStart)
	{
		if (bLogInitialSeeder)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[TrafficInitialSeeder] Carril demasiado corto: %s | Length=%.1f | Start=%.1f | End=%.1f"),
				*GetNameSafe(Lane),
				LaneLength,
				UsableStart,
				UsableEnd);
		}

		return;
	}

	const float UsableLength = UsableEnd - UsableStart;

    const float EffectiveSpacingCm =
        LaneConfig.MinSpacingCm + LaneConfig.ExtraSafetySpacingCm;

    const int32 MaxCarsBySpacing =
        FMath::FloorToInt(
            UsableLength / FMath::Max(100.f, EffectiveSpacingCm)
        ) + 1;

    const int32 NumCarsToSpawn =
        FMath::Min(LaneConfig.CarsToSpawn, MaxCarsBySpacing);

	if (NumCarsToSpawn <= 0)
	{
		return;
	}

	const float Step = FMath::Max(EffectiveSpacingCm, UsableLength / static_cast<float>(NumCarsToSpawn));

	int32 SpawnedOnLane = 0;

	for (int32 i = 0; i < NumCarsToSpawn; ++i)
	{
		float S = UsableStart + Step * i + Step * 0.5f;

		S += LaneConfig.LanePhaseOffsetCm;

		if (bRandomizeOffsetInsideSlot)
		{
			S += FMath::FRandRange(
				-FMath::Abs(LaneConfig.RandomOffsetCm),
				FMath::Abs(LaneConfig.RandomOffsetCm)
			);
		}

		S = FMath::Clamp(S, UsableStart, UsableEnd);

		const FVector Location =
			Lane->Spline->GetLocationAtDistanceAlongSpline(
				S,
				ESplineCoordinateSpace::World
			);

		const FRotator Rotation =
			Lane->Spline->GetRotationAtDistanceAlongSpline(
				S,
				ESplineCoordinateSpace::World
			);

		const FTransform SpawnTransform(
			Rotation,
			Location + FVector(0.f, 0.f, SpawnZOffsetCm)
		);

		TSubclassOf<ATrafficCar> SelectedClass = ChooseInitialVehicleClassForLane(Lane);

		if (!SelectedClass)
		{
			if (bLogInitialSeeder)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("[TrafficInitialSeeder] No hay clase válida para spawn inicial en carril %s"),
					*GetNameSafe(Lane));
			}

			continue;
		}

		ATrafficCar* SpawnedCar = PoolManagerRef->SpawnPooledCarByClass(SelectedClass, SpawnTransform);

		if (!SpawnedCar)
		{
			if (bLogInitialSeeder)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("[TrafficInitialSeeder] No se pudo spawnear coche inicial en %s. ¿Pool sin coches libres?"),
					*GetNameSafe(Lane));
			}

			continue;
		}

		++SpawnedOnLane;
	}

	if (Lane->VehicleList)
	{
		Lane->VehicleList->UpdateAndSort();
	}

	if (bLogInitialSeeder)
	{
		UE_LOG(LogTemp, Log,
			TEXT("[TrafficInitialSeeder] Lane=%s | Spawned=%d | CarsRequested=%d"),
			*GetNameSafe(Lane),
			SpawnedOnLane,
			LaneConfig.CarsToSpawn);
	}
}