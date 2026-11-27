#include "Objects/TrafficSpawnArea.h"

#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "TimerManager.h"

#include "Objects/TrafficCar.h"
#include "Objects/TrafficPoolManager.h"
#include "Kismet/GameplayStatics.h"
#include "Objects/SplineRoad.h"
#include "Components/VehicleListComponent.h"
#include "Subsystems/TrafficMetricsSubsystem.h"

ATrafficSpawnArea::ATrafficSpawnArea()
{
	PrimaryActorTick.bCanEverTick = false;

	SceneRoot = CreateDefaultSubobject<USceneComponent>(TEXT("SceneRoot"));
	SetRootComponent(SceneRoot);

	SpawnBox = CreateDefaultSubobject<UBoxComponent>(TEXT("SpawnBox"));
	SpawnBox->SetupAttachment(SceneRoot);
	SpawnBox->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	SpawnBox->SetCollisionResponseToAllChannels(ECR_Ignore);
	SpawnBox->SetCollisionResponseToChannel(ECC_Pawn, ECR_Overlap);
	SpawnBox->SetCollisionResponseToChannel(ECC_Vehicle, ECR_Overlap);
	SpawnBox->SetCollisionResponseToChannel(ECC_WorldDynamic, ECR_Overlap);
	SpawnBox->SetGenerateOverlapEvents(true);
}

void ATrafficSpawnArea::BeginPlay()
{
	Super::BeginPlay();

	if (SpawnBox)
	{
		SpawnBox->OnComponentBeginOverlap.AddDynamic(this, &ATrafficSpawnArea::OnSpawnBoxBeginOverlap);
		SpawnBox->OnComponentEndOverlap.AddDynamic(this, &ATrafficSpawnArea::OnSpawnBoxEndOverlap);
	}

	if (!PoolManagerRef && bAutoFindPoolManager)
	{
		PoolManagerRef = Cast<ATrafficPoolManager>(UGameplayStatics::GetActorOfClass(GetWorld(), ATrafficPoolManager::StaticClass()));
	}

	ResolveSpawnRoad();

	if (bEnabled)
	{
		StartSpawnLoop();
	}
}

void ATrafficSpawnArea::StartSpawnLoop()
{
	if (!bEnabled || !GetWorld())
	{
		return;
	}

	ScheduleNextAttempt(0.2f);
}

void ATrafficSpawnArea::StopSpawnLoop()
{
	if (!GetWorld())
	{
		return;
	}

	GetWorld()->GetTimerManager().ClearTimer(SpawnTimerHandle);
}

void ATrafficSpawnArea::ScheduleNextAttempt(float DelaySeconds)
{
	if (!GetWorld())
	{
		return;
	}

	GetWorld()->GetTimerManager().SetTimer(
		SpawnTimerHandle,
		this,
		&ATrafficSpawnArea::TrySpawnVehicle,
		DelaySeconds,
		false
	);
}

bool ATrafficSpawnArea::CanSpawnNow() const
{
	if (!bEnabled || !GetWorld())
	{
		return false;
	}

	const float Now = GetWorld()->GetTimeSeconds();
	float EffectiveReservation = SpawnReservationTime;

	if (bReduceSpawnOnForcedMergeLane && IsForcedMergeSpawnLane())
	{
		EffectiveReservation += ForcedMergeLaneExtraReservationSec;
	}

	if ((Now - LastSuccessfulSpawnTime) < EffectiveReservation)
	{
		return false;
	}

	if (CarsInsideCount > 0)
	{
		return false;
	}

	if (IsSpawnLaneCongested())
	{
		return false;
	}

	return true;
}

void ATrafficSpawnArea::RefreshCarsInside()
{
    for (auto It = CarsInside.CreateIterator(); It; ++It)
    {
        ATrafficCar* Car = It->Get();

        if (!IsValid(Car) || !Car->IsPoolActive())
        {
            It.RemoveCurrent();
            continue;
        }

        if (!SpawnBox || !SpawnBox->IsOverlappingActor(Car))
        {
            It.RemoveCurrent();
            continue;
        }
    }

    CarsInsideCount = CarsInside.Num();
}

void ATrafficSpawnArea::TrySpawnVehicle()
{
	if (!bEnabled)
	{
		return;
	}

	RefreshCarsInside();

	if (!PoolManagerRef)
	{
		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Warning, TEXT("[%s] Spawn blocked: PoolManagerRef null"), *GetName());
		}

		ScheduleNextAttempt(SpawnIntervalBlocked);
		return;
	}

	if (!CanSpawnNow())
	{
		ConsecutiveCongestionBlocks = FMath::Min(
			ConsecutiveCongestionBlocks + 1,
			MaxCongestionPenaltySteps
		);

		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Log, TEXT("[%s] Spawn blocked: CarsInsideCount=%d | CongestionSteps=%d"),
				*GetName(), CarsInsideCount, ConsecutiveCongestionBlocks);
		}

		const float BaseBlocked =
			SpawnIntervalBlocked *
			FMath::FRandRange(SpawnBlockedJitterMin, SpawnBlockedJitterMax);

		const float ExtraPenalty =
			ConsecutiveCongestionBlocks * ExtraBlockedDelayPerCongestion;

		ScheduleNextAttempt(BaseBlocked + ExtraPenalty);
		return;
	}

	if (SpawnPool.Num() == 0)
	{
		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Warning, TEXT("[%s] Spawn blocked: SpawnPool vacío"), *GetName());
		}

		ScheduleNextAttempt(SpawnIntervalBlocked);
		return;
	}

	//ATrafficCar* SpawnedCar = PoolManagerRef->SpawnPooledCarFromAllowedClasses(SpawnPool, GetActorTransform());

	//////////////////////////////////////////////////////
	TSubclassOf<ATrafficCar> SelectedCarClass = ChooseVehicleClassByWeight();

	UE_LOG(LogTemp, Warning,
		TEXT("[%s] Selected vehicle class: %s | SpawnIntervalSuccess=%.2f"),
		*GetName(),
		*GetNameSafe(SelectedCarClass),
		SpawnIntervalSuccess);

	if (!SelectedCarClass)
	{
		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Warning, TEXT("[%s] Spawn blocked: no hay vehículos con peso válido"), *GetName());
		}

		ScheduleNextAttempt(SpawnIntervalBlocked);
		return;
	}

	FTransform SpawnTransform = GetActorTransform();

	if (SpawnBox)
	{
		SpawnTransform = SpawnBox->GetComponentTransform();
	}

	ATrafficCar* SpawnedCar = PoolManagerRef->SpawnPooledCarByClass(
		SelectedCarClass,
		SpawnTransform
	);
	//////////////////////////////////////////////////////



	if (SpawnedCar)
	{
		if (UWorld* World = GetWorld())
		{
			if (UGameInstance* GI = World->GetGameInstance())
			{
				if (UTrafficMetricsSubsystem* Metrics =
					GI->GetSubsystem<UTrafficMetricsSubsystem>())
				{
					Metrics->NotifyVehicleSpawned(SpawnedCar);
				}
			}
		}

		CarsInside.Add(SpawnedCar);
		CarsInsideCount = CarsInside.Num();

		LastSuccessfulSpawnTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

		ConsecutiveCongestionBlocks = FMath::Max(0, ConsecutiveCongestionBlocks - 2);

		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Log, TEXT("[%s] Spawn OK: %s | CarsInsideCount=%d | CongestionSteps=%d"),
				*GetName(),
				*GetNameSafe(SpawnedCar),
				CarsInsideCount,
				ConsecutiveCongestionBlocks);
		}

		float SuccessMultiplier = 1.0f;
		if (bReduceSpawnOnForcedMergeLane && IsForcedMergeSpawnLane())
		{
			SuccessMultiplier = ForcedMergeLaneSpawnMultiplier;
		}

		const float NextDelay =	SpawnIntervalSuccess *	SuccessMultiplier *	FMath::FRandRange(SpawnSuccessJitterMin, SpawnSuccessJitterMax);
		ScheduleNextAttempt(NextDelay);
	}
	else
	{
		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Warning, TEXT("[%s] Spawn failed: no hay coches libres en ninguna clase permitida"), *GetName());
		}

		const float NextBlocked =
			SpawnIntervalBlocked *
			FMath::FRandRange(SpawnBlockedJitterMin, SpawnBlockedJitterMax);

		ScheduleNextAttempt(NextBlocked);
	}
}

void ATrafficSpawnArea::OnSpawnBoxBeginOverlap(
	UPrimitiveComponent* OverlappedComp,
	AActor* OtherActor,
	UPrimitiveComponent* OtherComp,
	int32 OtherBodyIndex,
	bool bFromSweep,
	const FHitResult& SweepResult
)
{
	ATrafficCar* TrafficCar = Cast<ATrafficCar>(OtherActor);
	if (!TrafficCar)
	{
		return;
	}

	if (!CarsInside.Contains(TrafficCar))
	{
		CarsInside.Add(TrafficCar);
		CarsInsideCount = CarsInside.Num();

		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Log, TEXT("[%s] ENTER -> CarsInsideCount=%d (%s)"),
				*GetName(), CarsInsideCount, *GetNameSafe(TrafficCar));
		}
	}
}

void ATrafficSpawnArea::OnSpawnBoxEndOverlap(
	UPrimitiveComponent* OverlappedComp,
	AActor* OtherActor,
	UPrimitiveComponent* OtherComp,
	int32 OtherBodyIndex
)
{
	ATrafficCar* TrafficCar = Cast<ATrafficCar>(OtherActor);
	if (!TrafficCar)
	{
		return;
	}

	if (CarsInside.Contains(TrafficCar))
	{
		CarsInside.Remove(TrafficCar);
		CarsInsideCount = CarsInside.Num();

		if (bLogSpawnArea)
		{
			UE_LOG(LogTemp, Log, TEXT("[%s] EXIT -> CarsInsideCount=%d (%s)"),
				*GetName(), CarsInsideCount, *GetNameSafe(TrafficCar));
		}
	}
}

bool ATrafficSpawnArea::ResolveSpawnRoad()
{
	CachedSpawnRoad = nullptr;

	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}

	TArray<AActor*> Roads;
	UGameplayStatics::GetAllActorsOfClass(World, ASplineRoad::StaticClass(), Roads);

	const FVector SpawnLoc = GetActorLocation();
	float BestDist = TNumericLimits<float>::Max();

	for (AActor* A : Roads)
	{
		ASplineRoad* Road = Cast<ASplineRoad>(A);
		if (!Road || !Road->Spline || !Road->VehicleList)
		{
			continue;
		}

		const FVector Closest = Road->Spline->FindLocationClosestToWorldLocation(
			SpawnLoc,
			ESplineCoordinateSpace::World
		);

		const float Dist = FVector::DistSquared(SpawnLoc, Closest);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			CachedSpawnRoad = Road;
		}
	}

	return CachedSpawnRoad != nullptr;
}

bool ATrafficSpawnArea::IsSpawnLaneCongested() const
{
	if (!bBlockWhenLaneCongested)
	{
		return false;
	}

	if (!CachedSpawnRoad || !CachedSpawnRoad->Spline || !CachedSpawnRoad->VehicleList)
	{
		return false;
	}

	const USplineComponent* Spline = CachedSpawnRoad->Spline;
	const float SpawnKey = Spline->FindInputKeyClosestToWorldLocation(GetActorLocation());
	const float SpawnS = Spline->GetDistanceAlongSplineAtSplineInputKey(SpawnKey);

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	CachedSpawnRoad->VehicleList->GetNeighborsByDistance(SpawnS, Pred, Succ);

	// 1) Hueco frontal inmediato
	if (Succ)
	{
		float FrontRearS = 0.f;
		float FrontFrontS = 0.f;

		if (CachedSpawnRoad->VehicleList->GetVehicleBounds(Succ, FrontRearS, FrontFrontS))
		{
			const float SpawnFrontS = SpawnS + 225.f; // medio coche aprox.
			float GapFront = FrontRearS - SpawnFrontS;
			if (GapFront < 0.f)
			{
				GapFront += Spline->GetSplineLength();
			}

			if (GapFront < MinSpawnFrontGapCm)
			{
				return true;
			}
		}
	}

	// 2) Densidad en ventana aguas abajo
	TArray<AActor*> AllCars;
	UGameplayStatics::GetAllActorsOfClass(GetWorld(), ATrafficCar::StaticClass(), AllCars);

	int32 CarsAhead = 0;
	const float LaneLen = Spline->GetSplineLength();

	for (AActor* A : AllCars)
	{
		const ATrafficCar* Car = Cast<ATrafficCar>(A);
		if (!Car || !Car->IsPoolActive() || Car->SplineActor != CachedSpawnRoad)
		{
			continue;
		}

		const float CarKey = Spline->FindInputKeyClosestToWorldLocation(Car->GetActorLocation());
		const float CarS = Spline->GetDistanceAlongSplineAtSplineInputKey(CarKey);

		float Delta = CarS - SpawnS;
		if (Delta < 0.f)
		{
			Delta += LaneLen;
		}

		if (Delta >= 0.f && Delta <= CongestionLookAheadCm)
		{
			++CarsAhead;
			if (CarsAhead >= MaxCarsAheadInWindow)
			{
				return true;
			}
		}
	}

	return false;
}

bool ATrafficSpawnArea::IsForcedMergeSpawnLane() const
{
	return CachedSpawnRoad &&
		CachedSpawnRoad->bIsForcedMergeLane &&
		CachedSpawnRoad->MergeTargetLane != nullptr;
}

TSubclassOf<ATrafficCar> ATrafficSpawnArea::ChooseVehicleClassByWeight() const
{
	if (SpawnPool.Num() == 0)
	{
		return nullptr;
	}

	TArray<FTrafficSpawnVehicleOption> ValidOptions;
	int32 TotalWeight = 0;

	const bool bThisIsLeftLane =
		CachedSpawnRoad &&
		CachedSpawnRoad->LaneSide == ETrafficLaneSide::LeftMost;

	for (const FTrafficSpawnVehicleOption& Option : SpawnPool)
	{
		if (!Option.CarClass || Option.SpawnWeight <= 0)
		{
			continue;
		}

		const ATrafficCar* DefaultCar = Option.CarClass->GetDefaultObject<ATrafficCar>();
		if (!DefaultCar)
		{
			continue;
		}

		const bool bIsHeavy =
			DefaultCar->IsHeavyVehicle();

		if (bBlockHeavyVehiclesOnLeftLane && bThisIsLeftLane && bIsHeavy)
		{
			if (bLogBlockedVehicleTypeByLane)
			{
				UE_LOG(LogTemp, Log,
					TEXT("[%s] Heavy vehicle skipped on left lane: %s"),
					*GetName(),
					*GetNameSafe(Option.CarClass));
			}

			continue;
		}

		if (Option.SpawnWeight <= 0)
			continue;
			
		ValidOptions.Add(Option);
		TotalWeight += Option.SpawnWeight;
	}

	if (TotalWeight <= 0)
	{
		return nullptr;
	}
	
	UE_LOG(LogTemp, Warning, TEXT("[%s] ---- Spawn weights ----"), *GetName());

	for (const FTrafficSpawnVehicleOption& Option : ValidOptions)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[%s] Class=%s | Weight=%d"),
			*GetName(),
			*GetNameSafe(Option.CarClass),
			Option.SpawnWeight);
	}

	UE_LOG(LogTemp, Warning,
		TEXT("[%s] TotalWeight=%d"),
		*GetName(),
		TotalWeight);

	const int32 RandomValue = FMath::RandRange(1, TotalWeight);

	int32 AccumulatedWeight = 0;

	for (const FTrafficSpawnVehicleOption& Option : ValidOptions)
	{
		AccumulatedWeight += Option.SpawnWeight;

		if (RandomValue <= AccumulatedWeight)
		{
			return Option.CarClass;
		}
	}

	return nullptr;
}

void ATrafficSpawnArea::SetSpawnWeightForClass(TSubclassOf<ATrafficCar> CarClass, int32 NewWeight)
{
	if (!CarClass)
	{
		return;
	}

	const int32 ClampedWeight = FMath::Max(0, NewWeight);

	for (FTrafficSpawnVehicleOption& Option : SpawnPool)
	{
		if (Option.CarClass == CarClass)
		{
			Option.SpawnWeight = ClampedWeight;
			return;
		}
	}
}

void ATrafficSpawnArea::SetSpawnWeights(const TArray<TSubclassOf<ATrafficCar>>& CarClasses, const TArray<int32>& NewWeights)
{
	const int32 Count = FMath::Min(CarClasses.Num(), NewWeights.Num());

	for (int32 i = 0; i < Count; ++i)
	{
		SetSpawnWeightForClass(CarClasses[i], NewWeights[i]);
	}
}

void ATrafficSpawnArea::SetTrafficDensity(float NormalizedDensity)
{
	CurrentDensity = FMath::Clamp(NormalizedDensity, 0.0f, 1.0f);

	SpawnIntervalSuccess = FMath::Lerp(
		MaxSpawnIntervalForMinDensity,
		MinSpawnIntervalForMaxDensity,
		CurrentDensity
	);

	if (!bEnabled)
	{
		StopSpawnLoop();
	}
}

float ATrafficSpawnArea::GetTrafficDensity() const
{
	return CurrentDensity;
}

void ATrafficSpawnArea::SetTrafficDensityPercent(float DensityPercent)
{
	CurrentDensityPercent = FMath::Clamp(DensityPercent, 0.f, 100.f);

	const float Alpha = CurrentDensityPercent / 100.f;

	SpawnIntervalSuccess = FMath::Lerp(
		MaxSpawnIntervalForMinDensity,
		MinSpawnIntervalForMaxDensity,
		Alpha
	);

	bEnabled = CurrentDensityPercent > 0.f;

	if (bEnabled)
	{
		StartSpawnLoop();
	}
	else
	{
		StopSpawnLoop();
	}
}

float ATrafficSpawnArea::GetTrafficDensityPercent() const
{
	return CurrentDensityPercent;
}

void ATrafficSpawnArea::ApplyTrafficIntensity(float VehiclesPerHour, float HeavyVehiclesPerHour)
{
	const float SafeIntensity = FMath::Max(0.f, VehiclesPerHour);
	const float SafeHeavy = FMath::Clamp(HeavyVehiclesPerHour, 0.f, SafeIntensity);

	if (SafeIntensity <= 0.f)
	{
		bEnabled = false;
		SpawnIntervalSuccess = 999999.f;
		StopSpawnLoop();

		UE_LOG(LogTemp, Warning,
			TEXT("[%s] ApplyTrafficIntensity OFF | Intensity=%.1f | Heavy=%.1f"),
			*GetName(), VehiclesPerHour, HeavyVehiclesPerHour);

		return;
	}

	bEnabled = true;
	SpawnIntervalSuccess = 3600.f / SafeIntensity;
	StartSpawnLoop();

	UE_LOG(LogTemp, Warning,
		TEXT("[%s] ApplyTrafficIntensity OK | Intensity=%.1f veh/h | Heavy=%.1f veh/h | Interval=%.2f s"),
		*GetName(), SafeIntensity, SafeHeavy, SpawnIntervalSuccess);
}