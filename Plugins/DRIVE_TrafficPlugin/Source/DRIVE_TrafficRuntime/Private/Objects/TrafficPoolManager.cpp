#include "Objects/TrafficPoolManager.h"
#include "Objects/TrafficLog.h"
#include "Objects/TrafficCar.h"
#include "Subsystems/TrafficMetricsSubsystem.h"

ATrafficPoolManager::ATrafficPoolManager()
{
	PrimaryActorTick.bCanEverTick = false;
}

void ATrafficPoolManager::BeginPlay()
{
	Super::BeginPlay();

	if (bBuildPoolOnBeginPlay)
	{
		BuildPool();
		LogPoolStatus();
	}
}

bool ATrafficPoolManager::IsPoolAlreadyBuilt() const
{
	for (const auto& Pair : AvailableCarsByClass)
	{
		if (Pair.Value.Cars.Num() > 0)
		{
			return true;
		}
	}

	return ActiveCars.Num() > 0;
}

void ATrafficPoolManager::BuildPool()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	// Evitar duplicar el prewarm si alguien llama dos veces
	if (IsPoolAlreadyBuilt())
	{
		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning, TEXT("TrafficPoolManager::BuildPool -> el pool ya estaba construido, se omite reconstrucción"));
		}
		return;
	}

	for (const FTrafficPoolConfig& Config : PoolConfigs)
	{
		if (!Config.CarClass)
		{
			continue;
		}

		FTrafficPoolBucket& Bucket = AvailableCarsByClass.FindOrAdd(Config.CarClass);

		for (int32 i = 0; i < Config.PrewarmCount; ++i)
		{
			ATrafficCar* Car = World->SpawnActor<ATrafficCar>(
				Config.CarClass,
				FVector(0.f, 0.f, 5000.f),
				FRotator::ZeroRotator
			);

			if (!Car)
			{
				continue;
			}

			// Forzamos modo pool para estas instancias
			Car->bUsePooling = true;
			Car->bAutoActivateOnBeginPlay = false;

			// La dejamos dormida e invisible
			Car->DeactivateToPool();

			AllPooledCars.Add(Car);
			Bucket.Cars.Add(Car);
		}

		if (bLogPoolEvents)
		{
			UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::BuildPool -> clase %s, prewarm=%d, disponibles=%d"),
				*GetNameSafe(Config.CarClass),
				Config.PrewarmCount,
				Bucket.Cars.Num());
		}
	}

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::BuildPool -> total disponibles=%d"),
			GetTotalAvailableCount());
	}
}

ATrafficCar* ATrafficPoolManager::AcquireFreeCarInternal(TSubclassOf<ATrafficCar> CarClass)
{
	if (!CarClass)
	{
		return nullptr;
	}

	FTrafficPoolBucket* FoundBucket = AvailableCarsByClass.Find(CarClass);
	if (!FoundBucket)
	{
		return nullptr;
	}

	while (FoundBucket->Cars.Num() > 0)
	{
		ATrafficCar* Car = FoundBucket->Cars.Last().Get();
		FoundBucket->Cars.RemoveAt(FoundBucket->Cars.Num() - 1);

		if (!IsValid(Car) || Car->IsActorBeingDestroyed() || !Car->GetWorld())
		{
			if (bLogPoolEvents)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("TrafficPoolManager::AcquireFreeCarInternal -> descartando coche inválido de clase %s"),
					*GetNameSafe(CarClass));
			}
			continue;
		}

		if (bLogPoolEvents)
		{
			UE_LOG(LogTrafficCar, Log,
				TEXT("TrafficPoolManager::AcquireFreeCarInternal -> adquirido %s de clase %s, quedan=%d"),
				*GetNameSafe(Car),
				*GetNameSafe(CarClass),
				FoundBucket->Cars.Num());
		}

		return Car;
	}

	return nullptr;
}

ATrafficCar* ATrafficPoolManager::AcquireCarByClass(TSubclassOf<ATrafficCar> CarClass)
{
	return AcquireFreeCarInternal(CarClass);
}

ATrafficCar* ATrafficPoolManager::AcquireAnyConfiguredCar()
{
	if (PoolConfigs.Num() == 0)
	{
		return nullptr;
	}

	TArray<int32> Indices;
	Indices.Reserve(PoolConfigs.Num());

	for (int32 i = 0; i < PoolConfigs.Num(); ++i)
	{
		if (PoolConfigs[i].CarClass)
		{
			Indices.Add(i);
		}
	}

	if (Indices.Num() == 0)
	{
		return nullptr;
	}

	// Mezclamos orden para no favorecer siempre la primera clase
	for (int32 i = 0; i < Indices.Num(); ++i)
	{
		const int32 SwapIdx = FMath::RandRange(i, Indices.Num() - 1);
		Indices.Swap(i, SwapIdx);
	}

	for (int32 ConfigIndex : Indices)
	{
		const TSubclassOf<ATrafficCar> CarClass = PoolConfigs[ConfigIndex].CarClass;
		if (ATrafficCar* Car = AcquireFreeCarInternal(CarClass))
		{
			return Car;
		}
	}

	return nullptr;
}

void ATrafficPoolManager::AddActiveCarInternal(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	ActiveCars.AddUnique(Car);

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::AddActiveCarInternal -> %s activo, activos=%d"),
			*GetNameSafe(Car),
			ActiveCars.Num());
	}
}

void ATrafficPoolManager::RemoveActiveCarInternal(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	ActiveCars.Remove(Car);

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::RemoveActiveCarInternal -> %s retirado, activos=%d"),
			*GetNameSafe(Car),
			ActiveCars.Num());
	}
}

void ATrafficPoolManager::RegisterActivatedCar(ATrafficCar* Car)
{
	AddActiveCarInternal(Car);
}

void ATrafficPoolManager::ReturnCarToPool(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	if (UWorld* World = GetWorld())
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UTrafficMetricsSubsystem* Metrics =
				GI->GetSubsystem<UTrafficMetricsSubsystem>())
			{
				Metrics->NotifyVehicleDespawned(Car);
			}
		}
	}

	RemoveActiveCarInternal(Car);

	TSubclassOf<ATrafficCar> CarClass = Car->GetClass();

	Car->DeactivateToPool();

	FTrafficPoolBucket& Bucket = AvailableCarsByClass.FindOrAdd(CarClass);
	Bucket.Cars.Add(Car);

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("TrafficPoolManager::ReturnCarToPool -> %s devuelto a clase %s, disponibles=%d"),
			*GetNameSafe(Car),
			*GetNameSafe(CarClass),
			Bucket.Cars.Num());
	}
}
ATrafficCar* ATrafficPoolManager::SpawnPooledCarByClass(TSubclassOf<ATrafficCar> CarClass, FTransform SpawnTransform)
{
	ATrafficCar* Car = AcquireFreeCarInternal(CarClass);

	if (Car)
	{
		Car->ApplyRoadSpeedProfile(ActiveRoadSpeedProfile);
	}

	if (!Car)
	{
		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning, TEXT("TrafficPoolManager::SpawnPooledCarByClass -> no hay coches disponibles de clase %s"),
				*GetNameSafe(CarClass));
		}
		return nullptr;
	}

	Car->ActivateFromPoolAtTransform(SpawnTransform, this);

	if (!Car->IsPoolActive())
	{
		if (IsValid(Car) && !Car->IsActorBeingDestroyed() && Car->GetWorld())
		{
			FTrafficPoolBucket& Bucket = AvailableCarsByClass.FindOrAdd(CarClass);
			Bucket.Cars.Add(Car);
		}

		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("TrafficPoolManager::SpawnPooledCarByClass -> %s no pudo activarse, se devuelve al pool"),
				*GetNameSafe(Car));
		}

		return nullptr;
	}

	AddActiveCarInternal(Car);

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::SpawnPooledCarByClass -> activado %s"),
			*GetNameSafe(Car));
	}

	return Car;
}

ATrafficCar* ATrafficPoolManager::SpawnAnyConfiguredPooledCar(FTransform SpawnTransform)
{
	ATrafficCar* Car = AcquireAnyConfiguredCar();

	if (Car)
	{
		Car->ApplyRoadSpeedProfile(ActiveRoadSpeedProfile);
	}

	if (!Car)
	{
		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning, TEXT("TrafficPoolManager::SpawnAnyConfiguredPooledCar -> no hay coches disponibles en ninguna clase"));
		}
		return nullptr;
	}

	Car->ActivateFromPoolAtTransform(SpawnTransform, this);

	if (!Car->IsPoolActive())
	{
		if (IsValid(Car) && !Car->IsActorBeingDestroyed() && Car->GetWorld())
		{
			FTrafficPoolBucket& Bucket = AvailableCarsByClass.FindOrAdd(Car->GetClass());
			Bucket.Cars.Add(Car);
		}

		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("TrafficPoolManager::SpawnAnyConfiguredPooledCar -> %s no pudo activarse, se devuelve al pool"),
				*GetNameSafe(Car));
		}

		return nullptr;
	}

	AddActiveCarInternal(Car);

	if (bLogPoolEvents)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("TrafficPoolManager::SpawnAnyConfiguredPooledCar -> activado %s"),
			*GetNameSafe(Car));
	}

	return Car;
}

int32 ATrafficPoolManager::GetAvailableCountByClass(TSubclassOf<ATrafficCar> CarClass) const
{
	if (!CarClass)
	{
		return 0;
	}

	const FTrafficPoolBucket* FoundBucket = AvailableCarsByClass.Find(CarClass);
	return FoundBucket ? FoundBucket->Cars.Num() : 0;
}

int32 ATrafficPoolManager::GetActiveCount() const
{
	return ActiveCars.Num();
}

void ATrafficPoolManager::GetActiveCars(TArray<ATrafficCar*>& OutActiveCars) const
{
	OutActiveCars.Reset();

	for (ATrafficCar* Car : ActiveCars)
	{
		if (IsValid(Car) && Car->IsPoolActive())
		{
			OutActiveCars.Add(Car);
		}
	}
}

int32 ATrafficPoolManager::GetTotalAvailableCount() const
{
	int32 Total = 0;

	for (const auto& Pair : AvailableCarsByClass)
	{
		Total += Pair.Value.Cars.Num();
	}

	return Total;
}

ATrafficCar* ATrafficPoolManager::SpawnPooledCarFromAllowedClasses(
	const TArray<TSubclassOf<ATrafficCar>>& AllowedClasses,
	FTransform SpawnTransform)
{
	if (AllowedClasses.Num() == 0)
	{
		if (bLogPoolEvents)
		{
			UE_LOG(LogTemp, Warning, TEXT("SpawnPooledCarFromAllowedClasses -> AllowedClasses vacío"));
		}
		return nullptr;
	}

	TArray<TSubclassOf<ATrafficCar>> Shuffled = AllowedClasses;

	for (int32 i = 0; i < Shuffled.Num(); ++i)
	{
		const int32 SwapIdx = FMath::RandRange(i, Shuffled.Num() - 1);
		Shuffled.Swap(i, SwapIdx);
	}

	for (const TSubclassOf<ATrafficCar>& CarClass : Shuffled)
	{
		if (!CarClass)
		{
			continue;
		}

		ATrafficCar* Car = SpawnPooledCarByClass(CarClass, SpawnTransform);
		if (Car)
		{
			return Car;
		}
	}

	if (bLogPoolEvents)
	{
		UE_LOG(LogTemp, Warning, TEXT("SpawnPooledCarFromAllowedClasses -> ninguna clase pudo activarse"));
	}

	return nullptr;
}

void ATrafficPoolManager::LogPoolStatus() const
{
	for (const FTrafficPoolConfig& Config : PoolConfigs)
	{
		if (!Config.CarClass)
		{
			continue;
		}

		const int32 Available = GetAvailableCountByClass(Config.CarClass);
	}
}

void ATrafficPoolManager::SetActiveRoadSpeedProfile(ETrafficRoadSpeedProfile NewProfile)
{
    ActiveRoadSpeedProfile = NewProfile;
}