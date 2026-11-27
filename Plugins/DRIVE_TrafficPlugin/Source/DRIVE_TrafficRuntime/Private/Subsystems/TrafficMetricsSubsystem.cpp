#include "Subsystems/TrafficMetricsSubsystem.h"

#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Objects/TrafficSpawnArea.h"
#include "Objects/TrafficRoadObstacle.h"

#include "UWorldSimulationSubsystem.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Components/VehicleListComponent.h"
#include "Components/SplineComponent.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/PlatformFilemanager.h"
#include "Kismet/GameplayStatics.h"
#include "HAL/PlatformProcess.h"

void UTrafficMetricsSubsystem::Initialize(
	FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	ResetMetrics();
    StartLaneMetricsSampling();
}

void UTrafficMetricsSubsystem::Deinitialize()
{
	VehicleMetricsByCar.Empty();

    if (UWorld* World = GetWorld())
    {
        World->GetTimerManager().ClearTimer(LaneMetricsTimerHandle);
    }

	Super::Deinitialize();
}

float UTrafficMetricsSubsystem::GetSimTimeSeconds() const
{
	if (const UWorld* World = GetWorld())
	{
		if (const UWorldSimulationSubsystem* SimSubsystem =
			World->GetSubsystem<UWorldSimulationSubsystem>())
		{
			return SimSubsystem->BP_GetClockSimTimeSeconds();
		}
	}

	return 0.f;
}

float UTrafficMetricsSubsystem::GetSimDeltaSeconds() const
{
	if (const UWorld* World = GetWorld())
	{
		if (const UWorldSimulationSubsystem* SimSubsystem =
			World->GetSubsystem<UWorldSimulationSubsystem>())
		{
			return SimSubsystem->BP_GetClockLastSimDeltaSeconds();
		}
	}

	return 0.f;
}

int64 UTrafficMetricsSubsystem::GetSimFixedStep() const
{
	if (const UWorld* World = GetWorld())
	{
		if (const UWorldSimulationSubsystem* SimSubsystem =
			World->GetSubsystem<UWorldSimulationSubsystem>())
		{
			return SimSubsystem->BP_GetClockFixedStepCount();
		}
	}

	return 0;
}

void UTrafficMetricsSubsystem::ResetMetrics()
{
	GlobalMetrics = FTrafficGlobalMetrics();

	VehicleMetricsByCar.Empty();
	LaneMetricsByLane.Empty();

	ObstacleMetricsByActor.Empty();
	ActiveObstacleByCar.Empty();
	FirstObstacleSeenTimeByCar.Empty();
	FailedCarsByObstacle.Empty();

	ScadaIncidentSourceByCode.Empty();
	ActiveScadaIncidentSourceActor.Reset();
	ActiveScadaIncidentCode.Empty();

	SafetyEvents.Empty();

	// ================= INCIDENTES BASE =================
	BaseIncidentsById.Empty();
	IncidentIdBySourceActor.Empty();
	NextIncidentNumericId = 1;
	IncidentLaneById.Empty();
	IncidentIdByBlockingActor.Empty();

	FlowchartMetricsByIncidentId.Empty();
	ActiveFlowchartIncidentId.Empty();

	InitialReactionMetricsByIncidentId.Empty();

	NextVehicleId = 1;
}

ETrafficMetricVehicleType
UTrafficMetricsSubsystem::ConvertVehicleType(
	const ATrafficCar* Car) const
{
	if (!Car)
	{
		return ETrafficMetricVehicleType::Unknown;
	}

	switch (Car->VehicleType)
	{
	case ETrafficVehicleType::Car:
		return ETrafficMetricVehicleType::Car;

	case ETrafficVehicleType::Van:
		return ETrafficMetricVehicleType::Van;

	case ETrafficVehicleType::Truck:
		return ETrafficMetricVehicleType::Truck;

	default:
		return ETrafficMetricVehicleType::Unknown;
	}
}

FTrafficVehicleMetrics*
UTrafficMetricsSubsystem::FindVehicleMetrics(
	ATrafficCar* Car)
{
	if (!Car)
	{
		return nullptr;
	}

	return VehicleMetricsByCar.Find(Car);
}

FTrafficVehicleMetrics&
UTrafficMetricsSubsystem::FindOrCreateVehicleMetrics(
	ATrafficCar* Car)
{
	FTrafficVehicleMetrics* Existing =
		VehicleMetricsByCar.Find(Car);

	if (Existing)
	{
		return *Existing;
	}

	FTrafficVehicleMetrics NewMetrics;

	NewMetrics.VehicleId = NextVehicleId++;
	NewMetrics.VehicleName = GetNameSafe(Car);
	NewMetrics.VehicleType = ConvertVehicleType(Car);
	NewMetrics.SpawnTimeSec = GetSimTimeSeconds();

	VehicleMetricsByCar.Add(Car, NewMetrics);

	return VehicleMetricsByCar[Car];
}

int32 UTrafficMetricsSubsystem::NotifyVehicleSpawned(
	ATrafficCar* Car)
{
	if (!Car)
	{
		return -1;
	}

	const float Now = GetSimTimeSeconds();

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.SpawnTimeSec = Now;
	Metrics.DespawnTimeSec = -1.f;
	Metrics.VehicleName = GetNameSafe(Car);
	Metrics.VehicleType = ConvertVehicleType(Car);

	GlobalMetrics.VehiclesSpawned++;

	// ================= SPAWN INTERVAL =================
	// Calcula el tiempo entre este spawn y el spawn anterior.
	// El primer spawn no cuenta porque no existe spawn anterior.

	if (GlobalMetrics.LastSpawnTimeSec >= 0.f)
	{
		const float TimeSinceLastSpawn =
			Now - GlobalMetrics.LastSpawnTimeSec;

		if (TimeSinceLastSpawn >= 0.f)
		{
			GlobalMetrics.AccumulatedTimeBetweenSpawnsSec +=
				TimeSinceLastSpawn;

			GlobalMetrics.SpawnIntervalSamples++;
		}
	}

	GlobalMetrics.LastSpawnTimeSec = Now;

	// ================= SPAWNS BY TYPE =================

	switch (Metrics.VehicleType)
	{
	case ETrafficMetricVehicleType::Car:
		GlobalMetrics.SpawnedCars++;
		break;

	case ETrafficMetricVehicleType::Van:
		GlobalMetrics.SpawnedVans++;
		break;

	case ETrafficMetricVehicleType::Truck:
		GlobalMetrics.SpawnedTrucks++;
		break;

	default:
		GlobalMetrics.SpawnedUnknown++;
		break;
	}

	return Metrics.VehicleId;
}

void UTrafficMetricsSubsystem::NotifyVehicleDespawned(
	ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics* Metrics =
		FindVehicleMetrics(Car);

	if (!Metrics)
	{
		return;
	}

	Metrics->DespawnTimeSec = GetSimTimeSeconds();

	const float TravelTime =FMath::Max(0.f, Metrics->DespawnTimeSec - Metrics->SpawnTimeSec);

	GlobalMetrics.VehiclesDespawned++;
	GlobalMetrics.AccumulatedTravelTimeSec += TravelTime;
	GlobalMetrics.TravelTimeSamples++;
	GlobalMetrics.TotalDistanceCm += Metrics->DistanceTravelledCm;
	GlobalMetrics.TotalStoppedTimeSec += Metrics->StoppedTimeSec;
	GlobalMetrics.TotalStops += Metrics->StopCount;
}

void UTrafficMetricsSubsystem::NotifyVehicleSpeedSample(
	ATrafficCar* Car,
	float SpeedKmh,
	float DeltaTime)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.AccumulatedSpeedKmh += SpeedKmh;

	Metrics.SpeedSamples++;

	Metrics.MaxSpeedKmh =
		FMath::Max(Metrics.MaxSpeedKmh, SpeedKmh);

	GlobalMetrics.AccumulatedSpeedKmh += SpeedKmh;

	GlobalMetrics.SpeedSamples++;
}

void UTrafficMetricsSubsystem::NotifyVehicleDistanceSample(
	ATrafficCar* Car,
	float DistanceDeltaCm)
{
	if (!Car || DistanceDeltaCm <= 0.f)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.DistanceTravelledCm += DistanceDeltaCm;
}

void UTrafficMetricsSubsystem::NotifyVehicleStoppedSample(
	ATrafficCar* Car,
	float DeltaTime)
{
	if (!Car || DeltaTime <= 0.f)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	const float CurrentSpeedKmh =
		Car->GetForwardSpeedKmh();

	const bool bShouldEnterStoppedState =
		CurrentSpeedKmh < 1.0f;

	const bool bShouldExitStoppedState =
		CurrentSpeedKmh > 3.0f;

	// ==========================================================
	// ENTRAR EN ESTADO PARADO
	// ==========================================================

	if (!Metrics.bCurrentlyStopped &&
		bShouldEnterStoppedState)
	{
		Metrics.bCurrentlyStopped = true;

		Metrics.StopCount++;

		GlobalMetrics.TotalStops++;
	}

	// ==========================================================
	// SALIR DEL ESTADO PARADO
	// ==========================================================

	else if (Metrics.bCurrentlyStopped &&
		bShouldExitStoppedState)
	{
		Metrics.bCurrentlyStopped = false;
	}

	// ==========================================================
	// ACUMULAR TIEMPO PARADO
	// ==========================================================

	if (Metrics.bCurrentlyStopped)
	{
		Metrics.StoppedTimeSec += DeltaTime;

		GlobalMetrics.TotalStoppedTimeSec += DeltaTime;
	}
}

void UTrafficMetricsSubsystem::NotifyVehicleHardBrake(
	ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.HardBrakeCount++;
}

void UTrafficMetricsSubsystem::NotifyLaneChangeSuccess(ATrafficCar* Car, ASplineRoad* FromLane, ASplineRoad* ToLane)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& VehicleMetrics =
		FindOrCreateVehicleMetrics(Car);

	VehicleMetrics.LaneChangeSuccessCount++;

	if (FromLane)
	{
		FTrafficLaneMetrics& FromMetrics =
			LaneMetricsByLane.FindOrAdd(FromLane);

		FromMetrics.LaneName = GetNameSafe(FromLane);
		FromMetrics.LaneChangesOut++;
	}

	if (ToLane)
	{
		FTrafficLaneMetrics& ToMetrics =
			LaneMetricsByLane.FindOrAdd(ToLane);

		ToMetrics.LaneName = GetNameSafe(ToLane);
		ToMetrics.LaneChangesIn++;
	}
}

void UTrafficMetricsSubsystem::NotifyLaneChangeFailed(
	ATrafficCar* Car,
	ASplineRoad* FromLane,
	ASplineRoad* TargetLane)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.LaneChangeFailCount++;
}

void UTrafficMetricsSubsystem::NotifyVehicleMovingSample(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.bCurrentlyStopped = false;
}

void UTrafficMetricsSubsystem::NotifyVehicleBehindLeaderSample(
	ATrafficCar* Car,
	float GapCm,
	float DeltaTime)
{
	if (!Car || DeltaTime <= 0.f)
	{
		return;
	}

	FTrafficVehicleMetrics& Metrics =
		FindOrCreateVehicleMetrics(Car);

	Metrics.TimeBehindVehicleSec += DeltaTime;
	Metrics.MinLeaderGapCm = FMath::Min(Metrics.MinLeaderGapCm, GapCm);
}

void UTrafficMetricsSubsystem::SampleLaneMetrics()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UGameInstance* GI = World->GetGameInstance();
	if (!GI)
	{
		return;
	}

	URoadNetworkSubsystem* RoadNetwork =
		GI->GetSubsystem<URoadNetworkSubsystem>();

	if (!RoadNetwork)
	{
		return;
	}

	const TArray<TWeakObjectPtr<ASplineRoad>>& Lanes =
		RoadNetwork->GetRegisteredLanes();

	for (const TWeakObjectPtr<ASplineRoad>& LanePtr : Lanes)
	{
		ASplineRoad* Lane = LanePtr.Get();

		if (!Lane || !Lane->Spline || !Lane->VehicleList)
		{
			continue;
		}

		FTrafficLaneMetrics& Metrics =
			LaneMetricsByLane.FindOrAdd(Lane);

		Metrics.LaneName = GetNameSafe(Lane);

		const int32 VehicleCount =
			Lane->VehicleList->GetVehicleCount();

		const float LaneLengthCm =
			Lane->Spline->GetSplineLength();

		const float LaneLengthKm =
			LaneLengthCm / 100000.f;

		// ================= VEHICLE COUNT =================

		Metrics.AccumulatedVehicleCount += VehicleCount;
		Metrics.VehicleCountSamples++;

		// ================= AVERAGE SPEED =================

		const float AverageSpeedMs =
			Lane->VehicleList->GetAverageSpeedMs();

		const float AverageSpeedKmh =
			AverageSpeedMs * 3.6f;

		if (VehicleCount > 0)
		{
			Metrics.AccumulatedSpeedKmh += AverageSpeedKmh;
			Metrics.SpeedSamples++;
		}

		// ================= DENSITY =================

		const float DensityVehPerKm =
			VehicleCount / FMath::Max(0.001f, LaneLengthKm);

		Metrics.AccumulatedDensityVehPerKm += DensityVehPerKm;
		Metrics.DensitySamples++;

		// ================= OCCUPANCY =================

		const float ApproxVehicleLengthCm = 450.f;

		const float Occupancy =
			(VehicleCount * ApproxVehicleLengthCm) /
			FMath::Max(1.f, LaneLengthCm);

		Metrics.AccumulatedOccupancy += Occupancy;
		Metrics.OccupancySamples++;

		// ================= QUEUE LENGTH =================
		// Versión básica:
		// De momento consideramos como cola máxima el máximo número
		// de vehículos presentes simultáneamente en el carril.
		// Más adelante podemos refinarlo contando solo vehículos lentos/parados.

		Metrics.MaxQueueLength =
			FMath::Max(Metrics.MaxQueueLength, VehicleCount);
	}
}

void UTrafficMetricsSubsystem::StartLaneMetricsSampling()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	World->GetTimerManager().SetTimer(
		LaneMetricsTimerHandle,
		this,
		&UTrafficMetricsSubsystem::SampleLaneMetrics,
		1.0f,
		true
	);
}

void UTrafficMetricsSubsystem::NotifyObstacleRegistered(AActor* ObstacleActor, ASplineRoad* Lane, float ObstacleS)
{
	if (!ObstacleActor)
	{
		return;
	}

	// ================= MÉTRICAS ANTIGUAS DE OBSTÁCULO =================

	FTrafficObstacleMetrics& Metrics =
		ObstacleMetricsByActor.FindOrAdd(ObstacleActor);

	Metrics.ObstacleName = GetNameSafe(ObstacleActor);
	Metrics.LaneName = GetNameSafe(Lane);
	Metrics.RegisteredTimeSec = GetSimTimeSeconds();
	Metrics.UnregisteredTimeSec = -1.f;
	Metrics.ObstacleS = ObstacleS;
	Metrics.bActive = true;

	// ================= NUEVA FICHA BASE DE INCIDENCIA =================

	/*if (!FindIncidentBySourceActor(ObstacleActor))
	{
		if (!FindIncidentByAnyActor(ObstacleActor))
		{
			StartIncident(
				ObstacleActor,
				ETrafficIncidentType::RoadObject,
				Lane,
				ObstacleS
			);
		}
	}*/

	if (!FindIncidentBySourceActor(ObstacleActor))
	{
		if (!FindIncidentByAnyActor(ObstacleActor))
		{
			ETrafficIncidentType TypeForMetrics = ETrafficIncidentType::RoadObject;
			bool bDetectedImmediatelyForMetrics = false;

			if (const ATrafficRoadObstacle* RoadObstacle = Cast<ATrafficRoadObstacle>(ObstacleActor))
			{
				TypeForMetrics = RoadObstacle->IncidentType;
				bDetectedImmediatelyForMetrics = RoadObstacle->bDetectedImmediately;
			}

			StartIncident(
				ObstacleActor,
				TypeForMetrics,
				Lane,
				ObstacleS,
				bDetectedImmediatelyForMetrics
			);
		}
	}
}

void UTrafficMetricsSubsystem::NotifyObstacleUnregistered(AActor* ObstacleActor)
{
	if (!ObstacleActor)
	{
		return;
	}

	// ================= MÉTRICAS ANTIGUAS DE OBSTÁCULO =================

	FTrafficObstacleMetrics* Metrics = ObstacleMetricsByActor.Find(ObstacleActor);

	if (Metrics)
	{
		Metrics->UnregisteredTimeSec = GetSimTimeSeconds();
		Metrics->bActive = false;
	}

	// ================= NUEVA FICHA BASE DE INCIDENCIA =================

	MarkObjectCleared(ObstacleActor);
}

void UTrafficMetricsSubsystem::NotifyVehicleAffectedByObstacle(
	ATrafficCar* Car,
	AActor* ObstacleActor,
	float DistanceToObstacleCm)
{
	if (!Car || !ObstacleActor)
	{
		return;
	}

	// ================= MÉTRICAS ANTIGUAS DE OBSTÁCULO =================

	FTrafficObstacleMetrics& ObstacleMetrics =
		ObstacleMetricsByActor.FindOrAdd(ObstacleActor);

	ObstacleMetrics.ObstacleName = GetNameSafe(ObstacleActor);

	const bool bFirstTimeForThisCar =
		!ActiveObstacleByCar.Contains(Car) ||
		ActiveObstacleByCar[Car].Get() != ObstacleActor;

	if (bFirstTimeForThisCar)
	{
		ObstacleMetrics.AffectedVehicles++;

		ActiveObstacleByCar.Add(Car, ObstacleActor);
		FirstObstacleSeenTimeByCar.Add(Car, GetSimTimeSeconds());
	}

	NotifyVehicleAffectedByIncident(Car, ObstacleActor, DistanceToObstacleCm);
}

void UTrafficMetricsSubsystem::NotifyVehicleWaitingBehindObstacle(
	ATrafficCar* Car,
	AActor* ObstacleActor,
	float DeltaTime)
{
	if (!Car || !ObstacleActor || DeltaTime <= 0.f)
	{
		return;
	}

	FTrafficObstacleMetrics& ObstacleMetrics =
		ObstacleMetricsByActor.FindOrAdd(ObstacleActor);

	ObstacleMetrics.AccumulatedWaitingTimeSec += DeltaTime;
}

void UTrafficMetricsSubsystem::NotifyObstacleLaneChange(
	ATrafficCar* Car,
	AActor* ObstacleActor)
{
	if (!Car || !ObstacleActor)
	{
		return;
	}

	FTrafficObstacleMetrics& ObstacleMetrics =
		ObstacleMetricsByActor.FindOrAdd(ObstacleActor);

	ObstacleMetrics.LaneChangesByObstacle++;

	const float* FirstSeenTime =
		FirstObstacleSeenTimeByCar.Find(Car);

	if (FirstSeenTime)
	{
		const float ReactionTime =
			FMath::Max(0.f, GetSimTimeSeconds() - *FirstSeenTime);

		ObstacleMetrics.AccumulatedReactionTimeSec += ReactionTime;
		ObstacleMetrics.ReactionSamples++;
	}

	ActiveObstacleByCar.Remove(Car);
	FirstObstacleSeenTimeByCar.Remove(Car);
}

void UTrafficMetricsSubsystem::NotifyObstacleAvoidanceFailed(ATrafficCar* Car, AActor* ObstacleActor)
{
	if (!Car || !ObstacleActor)
	{
		return;
	}

	FTrafficObstacleFailedCars& FailedCars = FailedCarsByObstacle.FindOrAdd(ObstacleActor);

	// Si este coche ya fue contado para este obstáculo,
	// no lo volvemos a sumar.
	for (const TWeakObjectPtr<ATrafficCar>& ExistingCar : FailedCars.Cars)
	{
		if (ExistingCar.IsValid() && ExistingCar.Get() == Car)
		{
			return;
		}
	}

	FailedCars.Cars.Add(Car);

	FTrafficObstacleMetrics& ObstacleMetrics = ObstacleMetricsByActor.FindOrAdd(ObstacleActor);
	ObstacleMetrics.ObstacleName = GetNameSafe(ObstacleActor);
	ObstacleMetrics.FailedAvoidanceVehicles++;
}

void UTrafficMetricsSubsystem::NotifyObstacleQueueLength(
	AActor* ObstacleActor,
	int32 QueueLength)
{
	if (!ObstacleActor)
	{
		return;
	}

	FTrafficObstacleMetrics& ObstacleMetrics =
		ObstacleMetricsByActor.FindOrAdd(ObstacleActor);

	ObstacleMetrics.MaxQueueLength =
		FMath::Max(ObstacleMetrics.MaxQueueLength, QueueLength);
}

void UTrafficMetricsSubsystem::NotifySafetyEvent(
	ATrafficCar* Car,
	ETrafficSafetyEventType EventType,
	float Value,
	const FString& Details,
	ATrafficCar* OtherCar,
	ASplineRoad* Lane)
{
	if (!Car)
	{
		return;
	}

	FTrafficVehicleMetrics& VehicleMetrics =
		FindOrCreateVehicleMetrics(Car);

	FTrafficSafetyEvent Event;

	Event.TimeSec = GetSimTimeSeconds();
	Event.FixedStep = GetSimFixedStep();
	Event.EventType = EventType;
	Event.VehicleId = VehicleMetrics.VehicleId;
	Event.VehicleName = GetNameSafe(Car);
	Event.OtherVehicleName = GetNameSafe(OtherCar);
	Event.LaneName = GetNameSafe(Lane);
	Event.Value = Value;
	Event.Details = Details;

	SafetyEvents.Add(Event);

	switch (EventType)
	{
	case ETrafficSafetyEventType::MinDistance:
		GlobalMetrics.GlobalMinVehicleDistanceCm =
			FMath::Min(GlobalMetrics.GlobalMinVehicleDistanceCm, Value);
		break;

	case ETrafficSafetyEventType::LowTTC:
		GlobalMetrics.GlobalMinTTCSeconds =
			FMath::Min(GlobalMetrics.GlobalMinTTCSeconds, Value);
		break;

	case ETrafficSafetyEventType::EmergencyBrake:
		GlobalMetrics.EmergencyBrakeEvents++;
		break;

	case ETrafficSafetyEventType::Overlap:
		GlobalMetrics.OverlapOrCollisionEvents++;
		break;

	case ETrafficSafetyEventType::DangerousLaneChange:
		GlobalMetrics.DangerousLaneChangeEvents++;
		break;

	case ETrafficSafetyEventType::TooSmallLaneChangeGap:
		GlobalMetrics.TooSmallLaneChangeGapEvents++;
		break;

	case ETrafficSafetyEventType::Overspeed:
		GlobalMetrics.OverspeedEvents++;
		break;

	default:
		break;
	}
}

bool UTrafficMetricsSubsystem::SaveCSVFile(
	const FString& FileName,
	const FString& Content) const
{
	const FString Directory =
		FPaths::ProjectSavedDir() / TEXT("TrafficMetrics");

	IPlatformFile& PlatformFile =
		FPlatformFileManager::Get().GetPlatformFile();

	if (!PlatformFile.DirectoryExists(*Directory))
	{
		PlatformFile.CreateDirectoryTree(*Directory);
	}

	const FString FullPath =
		Directory / FileName;

	return FFileHelper::SaveStringToFile(
		Content,
		*FullPath
	);
}

void UTrafficMetricsSubsystem::ExportMetricsToCSV()
{
	const bool bSummaryOk =
		SaveCSVFile(
			TEXT("SimulationSummary.csv"),
			BuildSimulationSummaryCSV());

	const bool bVehiclesOk =
		SaveCSVFile(
			TEXT("VehicleMetrics.csv"),
			BuildVehicleMetricsCSV());

	const bool bLanesOk =
		SaveCSVFile(
			TEXT("LaneMetrics.csv"),
			BuildLaneMetricsCSV());

	const bool bObstaclesOk =
		SaveCSVFile(
			TEXT("ObstacleMetrics.csv"),
			BuildObstacleMetricsCSV());

	const bool bSafetyOk =
		SaveCSVFile(
			TEXT("SafetyEvents.csv"),
			BuildSafetyEventsCSV());

	const bool bIncidentsOk =
		SaveCSVFile(
			TEXT("IncidentBaseMetrics.csv"),
			BuildIncidentBaseMetricsCSV());

	const bool bFlowchartSummaryOk =
		SaveCSVFile(
			TEXT("FlowchartSummaryMetrics.csv"),
			BuildFlowchartSummaryMetricsCSV());

	const bool bFlowchartDecisionsOk =
		SaveCSVFile(
			TEXT("FlowchartDecisionMetrics.csv"),
			BuildFlowchartDecisionMetricsCSV());

	const bool bInitialReactionOk =
	SaveCSVFile(
		TEXT("InitialReactionMetrics.csv"),
		BuildInitialReactionMetricsCSV());
}

FString UTrafficMetricsSubsystem::BuildSimulationSummaryCSV() const
{
	FString CSV;

	CSV += TEXT("Metric,Value\n");

	const float AvgGlobalSpeed =
		GlobalMetrics.SpeedSamples > 0
		? GlobalMetrics.AccumulatedSpeedKmh /
			static_cast<float>(GlobalMetrics.SpeedSamples)
		: 0.f;

	const float AvgTravelTime =
		GlobalMetrics.TravelTimeSamples > 0
		? GlobalMetrics.AccumulatedTravelTimeSec /
			static_cast<float>(GlobalMetrics.TravelTimeSamples)
		: 0.f;

	const float AvgDistanceM =
		GlobalMetrics.VehiclesDespawned > 0
		? (GlobalMetrics.TotalDistanceCm / 100.f) /
			static_cast<float>(GlobalMetrics.VehiclesDespawned)
		: 0.f;

	const float AvgSpawnInterval =
		GlobalMetrics.SpawnIntervalSamples > 0
		? GlobalMetrics.AccumulatedTimeBetweenSpawnsSec /
			static_cast<float>(GlobalMetrics.SpawnIntervalSamples)
		: 0.f;

	CSV += FString::Printf(TEXT("SimTimeSeconds,%.3f\n"), GetSimTimeSeconds());
	CSV += FString::Printf(TEXT("FixedStep,%lld\n"), GetSimFixedStep());

	CSV += FString::Printf(TEXT("VehiclesSpawned,%d\n"), GlobalMetrics.VehiclesSpawned);
	CSV += FString::Printf(TEXT("VehiclesDespawned,%d\n"), GlobalMetrics.VehiclesDespawned);

	CSV += FString::Printf(TEXT("AvgGlobalSpeedKmh,%.3f\n"), AvgGlobalSpeed);
	CSV += FString::Printf(TEXT("AvgTravelTimeSec,%.3f\n"), AvgTravelTime);
	CSV += FString::Printf(TEXT("AvgDistanceM,%.3f\n"), AvgDistanceM);

	CSV += FString::Printf(TEXT("TotalStops,%d\n"), GlobalMetrics.TotalStops);
	CSV += FString::Printf(TEXT("TotalStoppedTimeSec,%.3f\n"), GlobalMetrics.TotalStoppedTimeSec);

	CSV += FString::Printf(TEXT("AvgSpawnIntervalSec,%.3f\n"), AvgSpawnInterval);
	CSV += FString::Printf(TEXT("SpawnedCars,%d\n"), GlobalMetrics.SpawnedCars);
	CSV += FString::Printf(TEXT("SpawnedVans,%d\n"), GlobalMetrics.SpawnedVans);
	CSV += FString::Printf(TEXT("SpawnedTrucks,%d\n"), GlobalMetrics.SpawnedTrucks);
	CSV += FString::Printf(TEXT("SpawnedUnknown,%d\n"), GlobalMetrics.SpawnedUnknown);

	CSV += FString::Printf(TEXT("GlobalMinVehicleDistanceCm,%.3f\n"), GlobalMetrics.GlobalMinVehicleDistanceCm);
	CSV += FString::Printf(TEXT("GlobalMinTTCSeconds,%.3f\n"), GlobalMetrics.GlobalMinTTCSeconds);
	CSV += FString::Printf(TEXT("EmergencyBrakeEvents,%d\n"), GlobalMetrics.EmergencyBrakeEvents);
	CSV += FString::Printf(TEXT("OverlapOrCollisionEvents,%d\n"), GlobalMetrics.OverlapOrCollisionEvents);
	CSV += FString::Printf(TEXT("DangerousLaneChangeEvents,%d\n"), GlobalMetrics.DangerousLaneChangeEvents);
	CSV += FString::Printf(TEXT("TooSmallLaneChangeGapEvents,%d\n"), GlobalMetrics.TooSmallLaneChangeGapEvents);
	CSV += FString::Printf(TEXT("OverspeedEvents,%d\n"), GlobalMetrics.OverspeedEvents);

	return CSV;
}

FString UTrafficMetricsSubsystem::BuildVehicleMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("VehicleId,VehicleName,Type,SpawnTimeSec,DespawnTimeSec,TravelTimeSec,AvgSpeedKmh,MaxSpeedKmh,StoppedTimeSec,StopCount,HardBrakeCount,LaneChangeSuccess,LaneChangeFail,DistanceM,TimeBehindVehicleSec,MinLeaderGapM\n");

	for (const auto& Pair : VehicleMetricsByCar)
	{
		const FTrafficVehicleMetrics& M = Pair.Value;

		const float TravelTime =
			M.DespawnTimeSec >= 0.f
			? FMath::Max(0.f, M.DespawnTimeSec - M.SpawnTimeSec)
			: FMath::Max(0.f, GetSimTimeSeconds() - M.SpawnTimeSec);

		const float AvgSpeed =
			M.SpeedSamples > 0
			? M.AccumulatedSpeedKmh / static_cast<float>(M.SpeedSamples)
			: 0.f;

		const float DistanceM =
			M.DistanceTravelledCm / 100.f;

		const float MinLeaderGapM =
			M.MinLeaderGapCm < BIG_NUMBER * 0.5f
			? M.MinLeaderGapCm / 100.f
			: -1.f;

		CSV += FString::Printf(
			TEXT("%d,%s,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%d,%.3f,%.3f,%.3f\n"),
			M.VehicleId,
			*M.VehicleName,
			static_cast<int32>(M.VehicleType),
			M.SpawnTimeSec,
			M.DespawnTimeSec,
			TravelTime,
			AvgSpeed,
			M.MaxSpeedKmh,
			M.StoppedTimeSec,
			M.StopCount,
			M.HardBrakeCount,
			M.LaneChangeSuccessCount,
			M.LaneChangeFailCount,
			DistanceM,
			M.TimeBehindVehicleSec,
			MinLeaderGapM
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::BuildLaneMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("LaneName,AvgVehicleCount,AvgSpeedKmh,AvgDensityVehPerKm,AvgOccupancy,MaxQueueLength,LaneChangesIn,LaneChangesOut\n");

	for (const auto& Pair : LaneMetricsByLane)
	{
		const FTrafficLaneMetrics& M = Pair.Value;

		const float AvgVehicleCount =
			M.VehicleCountSamples > 0
			? M.AccumulatedVehicleCount /
				static_cast<float>(M.VehicleCountSamples)
			: 0.f;

		const float AvgSpeed =
			M.SpeedSamples > 0
			? M.AccumulatedSpeedKmh /
				static_cast<float>(M.SpeedSamples)
			: 0.f;

		const float AvgDensity =
			M.DensitySamples > 0
			? M.AccumulatedDensityVehPerKm /
				static_cast<float>(M.DensitySamples)
			: 0.f;

		const float AvgOccupancy =
			M.OccupancySamples > 0
			? M.AccumulatedOccupancy /
				static_cast<float>(M.OccupancySamples)
			: 0.f;

		CSV += FString::Printf(
			TEXT("%s,%.3f,%.3f,%.3f,%.5f,%d,%d,%d\n"),
			*M.LaneName,
			AvgVehicleCount,
			AvgSpeed,
			AvgDensity,
			AvgOccupancy,
			M.MaxQueueLength,
			M.LaneChangesIn,
			M.LaneChangesOut
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::BuildObstacleMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("ObstacleName,LaneName,RegisteredTimeSec,UnregisteredTimeSec,ObstacleS,Active,AffectedVehicles,AvgReactionTimeSec,AccumulatedWaitingTimeSec,LaneChangesByObstacle,FailedAvoidanceVehicles,MaxQueueLength\n");

	for (const auto& Pair : ObstacleMetricsByActor)
	{
		const FTrafficObstacleMetrics& M = Pair.Value;

		const float AvgReactionTime =
			M.ReactionSamples > 0
			? M.AccumulatedReactionTimeSec /
				static_cast<float>(M.ReactionSamples)
			: 0.f;

		CSV += FString::Printf(
			TEXT("%s,%s,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%d,%d,%d\n"),
			*M.ObstacleName,
			*M.LaneName,
			M.RegisteredTimeSec,
			M.UnregisteredTimeSec,
			M.ObstacleS,
			M.bActive ? 1 : 0,
			M.AffectedVehicles,
			AvgReactionTime,
			M.AccumulatedWaitingTimeSec,
			M.LaneChangesByObstacle,
			M.FailedAvoidanceVehicles,
			M.MaxQueueLength
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::BuildSafetyEventsCSV() const
{
	FString CSV;

	CSV += TEXT("TimeSec,FixedStep,EventType,VehicleId,VehicleName,OtherVehicleName,LaneName,Value,Details\n");

	for (const FTrafficSafetyEvent& E : SafetyEvents)
	{
		CSV += FString::Printf(
			TEXT("%.3f,%lld,%d,%d,%s,%s,%s,%.3f,%s\n"),
			E.TimeSec,
			E.FixedStep,
			static_cast<int32>(E.EventType),
			E.VehicleId,
			*E.VehicleName,
			*E.OtherVehicleName,
			*E.LaneName,
			E.Value,
			*E.Details
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::GenerateIncidentId()
{
	const FString NewId = FString::Printf(
		TEXT("INC_%04d"),
		NextIncidentNumericId
	);

	NextIncidentNumericId++;

	return NewId;
}

FString UTrafficMetricsSubsystem::IncidentTypeToString(ETrafficIncidentType IncidentType) const
{
	switch (IncidentType)
	{
	case ETrafficIncidentType::RoadObject:
		return TEXT("RoadObject");

	case ETrafficIncidentType::Accident:
		return TEXT("Accident");

	case ETrafficIncidentType::BrokenVehicle:
		return TEXT("BrokenVehicle");

	case ETrafficIncidentType::LaneClosure:
		return TEXT("LaneClosure");

	case ETrafficIncidentType::Fire:
		return TEXT("Incendio");

	default:
		return TEXT("Unknown");
	}
}

FString UTrafficMetricsSubsystem::LaneSideToString(const ASplineRoad* Lane) const
{
	if (!Lane)
	{
		return TEXT("Unknown");
	}

	switch (Lane->LaneSide)
	{
	case ETrafficLaneSide::RightMost:
		return TEXT("RightMost");

	case ETrafficLaneSide::Middle:
		return TEXT("Middle");

	case ETrafficLaneSide::LeftMost:
		return TEXT("LeftMost");

	default:
		return TEXT("Unknown");
	}
}

ETrafficIncidentAffectedLaneScope UTrafficMetricsSubsystem::LaneToAffectedLaneScope(const ASplineRoad* Lane) const
{
	if (!Lane)
	{
		return ETrafficIncidentAffectedLaneScope::Unknown;
	}

	switch (Lane->LaneSide)
	{
	case ETrafficLaneSide::LeftMost:
		return ETrafficIncidentAffectedLaneScope::Left;

	case ETrafficLaneSide::RightMost:
		return ETrafficIncidentAffectedLaneScope::Right;

	case ETrafficLaneSide::Middle:
		return ETrafficIncidentAffectedLaneScope::Unknown;

	default:
		return ETrafficIncidentAffectedLaneScope::Unknown;
	}
}

FString UTrafficMetricsSubsystem::AffectedLaneScopeToString(ETrafficIncidentAffectedLaneScope Scope) const
{
	switch (Scope)
	{
	case ETrafficIncidentAffectedLaneScope::Left:
		return TEXT("Left");

	case ETrafficIncidentAffectedLaneScope::Right:
		return TEXT("Right");

	case ETrafficIncidentAffectedLaneScope::Both:
		return TEXT("Both");

	default:
		return TEXT("Unknown");
	}
}

bool UTrafficMetricsSubsystem::IsInitialActionValidForIncident(FName ActionName, const FTrafficIncidentBaseMetrics& Incident) const
{
	const FString Action = ActionName.ToString();

	// ================= ACCIONES QUE NO SON VÁLIDAS COMO ACCIÓN INICIAL =================

	if (Action.Equals(TEXT("E1_ACC_01"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("InicioFlujograma"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("RestauracionAccionesAvisos"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("CerrarIncidencia"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("FinRiesgo"), ESearchCase::IgnoreCase))
	{
		return false;
	}

	// ================= ACCIONES GENERALMENTE VÁLIDAS =================
	// Estas acciones son razonables como primera acción operativa
	// independientemente del carril concreto.

	if (Action.Equals(TEXT("LocalizacionIncidente"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("SOSDeiak112"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("JefeOperaciones"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("EPI"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("Megafonia"), ESearchCase::IgnoreCase) ||
		Action.Equals(TEXT("IluminacionRefuerzo"), ESearchCase::IgnoreCase))
	{
		return true;
	}

	// ================= ACCIONES DEPENDIENTES DEL CARRIL =================

	if (Action.Equals(TEXT("CorteCarrilDerecho"), ESearchCase::IgnoreCase))
	{
		return Incident.AffectedLaneScope ==
			ETrafficIncidentAffectedLaneScope::Right;
	}

	if (Action.Equals(TEXT("CorteCarrilIzquierdo"), ESearchCase::IgnoreCase))
	{
		return Incident.AffectedLaneScope ==
			ETrafficIncidentAffectedLaneScope::Left;
	}

	if (Action.Equals(TEXT("CierreTuboHastaSeccionAfectada"), ESearchCase::IgnoreCase))
	{
		return Incident.AffectedLaneScope ==
			ETrafficIncidentAffectedLaneScope::Both;
	}

	// Si no conocemos la acción, por seguridad la marcamos como no válida.
	return false;
}

FTrafficIncidentBaseMetrics* UTrafficMetricsSubsystem::FindIncidentBySourceActor(AActor* SourceActor)
{
	if (!SourceActor)
	{
		return nullptr;
	}

	const TWeakObjectPtr<AActor> SourceKey(SourceActor);

	FString* IncidentId = IncidentIdBySourceActor.Find(SourceKey);
	if (!IncidentId)
	{
		return nullptr;
	}

	return BaseIncidentsById.Find(*IncidentId);
}

int32 UTrafficMetricsSubsystem::CountActiveTrafficVehicles() const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return 0;
	}

	TArray<AActor*> FoundCars;
	UGameplayStatics::GetAllActorsOfClass(
		World,
		ATrafficCar::StaticClass(),
		FoundCars
	);

	int32 ActiveCount = 0;

	for (AActor* Actor : FoundCars)
	{
		ATrafficCar* Car = Cast<ATrafficCar>(Actor);
		if (!Car)
		{
			continue;
		}

		if (Car->IsPoolActive())
		{
			ActiveCount++;
		}
	}

	return ActiveCount;
}

float UTrafficMetricsSubsystem::ComputeTrafficDensityPercent() const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return 0.f;
	}

	TArray<AActor*> FoundSpawnAreas;
	UGameplayStatics::GetAllActorsOfClass(
		World,
		ATrafficSpawnArea::StaticClass(),
		FoundSpawnAreas
	);

	float TotalDensity = 0.f;
	int32 ValidSpawnAreaCount = 0;

	for (AActor* Actor : FoundSpawnAreas)
	{
		ATrafficSpawnArea* SpawnArea = Cast<ATrafficSpawnArea>(Actor);
		if (!SpawnArea)
		{
			continue;
		}

		if (!SpawnArea->bEnabled)
		{
			continue;
		}

		TotalDensity += SpawnArea->GetTrafficDensityPercent();
		ValidSpawnAreaCount++;
	}

	if (ValidSpawnAreaCount <= 0)
	{
		return 0.f;
	}

	return TotalDensity / static_cast<float>(ValidSpawnAreaCount);
}

FString UTrafficMetricsSubsystem::StartIncident(AActor* SourceActor, ETrafficIncidentType IncidentType, ASplineRoad* AffectedLane, float AffectedLaneS, bool bDetectedImmediately)
{
    if (!IsValid(SourceActor))
    {
        return FString();
    }

    const TWeakObjectPtr<AActor> SourceKey(SourceActor);

    if (FString* ExistingIncidentId = IncidentIdBySourceActor.Find(SourceKey))
    {
        if (bDetectedImmediately)
        {
            MarkObjectDetected(SourceActor);
        }

        return *ExistingIncidentId;
    }

    const float Now = GetSimTimeSeconds();
    const int64 FixedStep = GetSimFixedStep();

    FTrafficIncidentBaseMetrics NewIncident;

    NewIncident.IncidentId = GenerateIncidentId();
    NewIncident.IncidentType = IncidentType;

    NewIncident.SourceActorName = GetNameSafe(SourceActor);
    NewIncident.SourceWorldLocation = SourceActor->GetActorLocation();

    NewIncident.AffectedLaneName = GetNameSafe(AffectedLane);
    NewIncident.AffectedLaneSide = LaneSideToString(AffectedLane);
    NewIncident.AffectedLaneScope = LaneToAffectedLaneScope(AffectedLane);
    NewIncident.AffectedLaneS = AffectedLaneS;

    // Aparición física exacta.
    NewIncident.IncidentStartTime = Now;
    NewIncident.IncidentStartFixedStep = FixedStep;

    // MUY IMPORTANTE:
    // La detección SCADA ya no se rellena aquí automáticamente.
    NewIncident.ObjectDetectedTime = -1.f;
    NewIncident.ObjectDetectedFixedStep = -1;

    NewIncident.ObjectClearedTime = -1.f;
    NewIncident.ObjectClearedFixedStep = -1;

    // Se rellenan cuando SCADA detecta la incidencia.
    NewIncident.TrafficDensityPercentAtDetection = 0.f;
    NewIncident.ActiveVehiclesAtDetection = 0;
    NewIncident.NetworkDensityVehPerKmAtDetection = 0.f;
    NewIncident.AffectedLaneDensityVehPerKmAtDetection = 0.f;
    NewIncident.AffectedLaneVehiclesAtDetection = 0;
    NewIncident.AffectedLaneLengthKmAtDetection = 0.f;

    NewIncident.VehiclesAffectedCount = 0;

    BaseIncidentsById.Add(NewIncident.IncidentId, NewIncident);
    IncidentIdBySourceActor.Add(SourceKey, NewIncident.IncidentId);
    IncidentLaneById.Add(NewIncident.IncidentId, AffectedLane);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] START | Id=%s | Type=%s | Actor=%s | Lane=%s | Side=%s | Scope=%s | S=%.1f | StartTime=%.6f | StartStep=%lld"),
        *NewIncident.IncidentId,
        *IncidentTypeToString(NewIncident.IncidentType),
        *NewIncident.SourceActorName,
        *NewIncident.AffectedLaneName,
        *NewIncident.AffectedLaneSide,
        *AffectedLaneScopeToString(NewIncident.AffectedLaneScope),
        NewIncident.AffectedLaneS,
        NewIncident.IncidentStartTime,
        NewIncident.IncidentStartFixedStep
    );

    if (bDetectedImmediately)
    {
        MarkObjectDetected(SourceActor);
    }

    return NewIncident.IncidentId;
}

void UTrafficMetricsSubsystem::MarkObjectDetected(AActor* SourceActor)
{
    FTrafficIncidentBaseMetrics* Incident =
        FindIncidentBySourceActor(SourceActor);

    if (!Incident)
    {
        return;
    }

    if (Incident->ObjectDetectedTime >= 0.f)
    {
        return;
    }

    Incident->ObjectDetectedTime = GetSimTimeSeconds();
    Incident->ObjectDetectedFixedStep = GetSimFixedStep();

    FillIncidentDetectionSnapshot(*Incident);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] DETECTED | Id=%s | Actor=%s | DetectedTime=%.6f | DetectedStep=%lld | ConfigDensity=%.2f%% | NetworkDensity=%.3f veh/km | AffectedLaneDensity=%.3f veh/km | ActiveVehicles=%d"),
        *Incident->IncidentId,
        *Incident->SourceActorName,
        Incident->ObjectDetectedTime,
        Incident->ObjectDetectedFixedStep,
        Incident->TrafficDensityPercentAtDetection,
        Incident->NetworkDensityVehPerKmAtDetection,
        Incident->AffectedLaneDensityVehPerKmAtDetection,
        Incident->ActiveVehiclesAtDetection
    );
}

void UTrafficMetricsSubsystem::MarkObjectCleared(AActor* SourceActor)
{
    FTrafficIncidentBaseMetrics* Incident =
        FindIncidentBySourceActor(SourceActor);

    if (!Incident)
    {
        return;
    }

    if (Incident->ObjectClearedTime >= 0.f)
    {
        return;
    }

    Incident->ObjectClearedTime = GetSimTimeSeconds();
    Incident->ObjectClearedFixedStep = GetSimFixedStep();

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] CLEARED | Id=%s | Actor=%s | ClearedTime=%.6f | ClearedStep=%lld | PhysicalDuration=%.6f"),
        *Incident->IncidentId,
        *Incident->SourceActorName,
        Incident->ObjectClearedTime,
        Incident->ObjectClearedFixedStep,
        Incident->ObjectClearedTime - Incident->IncidentStartTime
    );

    //NotifyFieldChanged(SourceActor, TEXT("ObjectCleared"));
}

bool UTrafficMetricsSubsystem::GetIncidentById(
	const FString& IncidentId,
	FTrafficIncidentBaseMetrics& OutIncident
) const
{
	const FTrafficIncidentBaseMetrics* Found =
		BaseIncidentsById.Find(IncidentId);

	if (!Found)
	{
		return false;
	}

	OutIncident = *Found;
	return true;
}

void UTrafficMetricsSubsystem::GetAllBaseIncidents(
	TArray<FTrafficIncidentBaseMetrics>& OutIncidents
) const
{
	OutIncidents.Empty();

	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		OutIncidents.Add(Pair.Value);
	}

	OutIncidents.Sort([](
		const FTrafficIncidentBaseMetrics& A,
		const FTrafficIncidentBaseMetrics& B)
	{
		return A.IncidentStartTime < B.IncidentStartTime;
	});
}

void UTrafficMetricsSubsystem::DumpIncidentBaseMetricsToLog() const
{
	UE_LOG(LogTemp, Warning, TEXT("========== INCIDENT BASE METRICS =========="));

	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		const FTrafficIncidentBaseMetrics& Incident = Pair.Value;

		UE_LOG(LogTemp, Warning,
			TEXT("Id=%s | Type=%s | Actor=%s | Lane=%s | Side=%s | S=%.1f | Start=%.2f | Detected=%.2f | Cleared=%.2f | Density=%.1f%% | ActiveVehicles=%d | AffectedVehicles=%d"),
			*Incident.IncidentId,
			*IncidentTypeToString(Incident.IncidentType),
			*Incident.SourceActorName,
			*Incident.AffectedLaneName,
			*Incident.AffectedLaneSide,
			Incident.AffectedLaneS,
			Incident.IncidentStartTime,
			Incident.ObjectDetectedTime,
			Incident.ObjectClearedTime,
			Incident.TrafficDensityPercentAtDetection,
			Incident.ActiveVehiclesAtDetection,
			Incident.VehiclesAffectedCount
		);

		for (const FString& VehicleName : Incident.AffectedVehicleNames)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("    AffectedVehicle=%s"),
				*VehicleName
			);
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("==========================================="));
}

FString UTrafficMetricsSubsystem::BuildIncidentBaseMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("IncidentId,IncidentType,SourceActorName,SourceX,SourceY,SourceZ,AffectedLaneName,AffectedLaneSide,AffectedLaneScope,AffectedLaneS,IncidentStartTime,IncidentStartFixedStep,ObjectDetectedTime,ObjectDetectedFixedStep,ObjectClearedTime,ObjectClearedFixedStep,ConfiguredTrafficDensityPercentAtDetection,NetworkDensityVehPerKmAtDetection,AffectedLaneDensityVehPerKmAtDetection,AffectedLaneVehiclesAtDetection,AffectedLaneLengthKmAtDetection,ActiveVehiclesAtDetection,VehiclesAffectedCount,AffectedVehicleNames\n");

	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		const FTrafficIncidentBaseMetrics& M = Pair.Value;

		FString VehiclesText;

		for (int32 i = 0; i < M.AffectedVehicleNames.Num(); ++i)
		{
			if (i > 0)
			{
				VehiclesText += TEXT("|");
			}

			VehiclesText += M.AffectedVehicleNames[i];
		}

		CSV += FString::Printf(
			TEXT("%s,%s,%s,%.3f,%.3f,%.3f,%s,%s,%s,%.3f,%.3f,%lld,%.3f,%lld,%.3f,%lld,%.3f,%.3f,%.3f,%d,%.3f,%d,%d,%s\n"),
			*M.IncidentId,
			*IncidentTypeToString(M.IncidentType),
			*M.SourceActorName,
			M.SourceWorldLocation.X,
			M.SourceWorldLocation.Y,
			M.SourceWorldLocation.Z,
			*M.AffectedLaneName,
			*M.AffectedLaneSide,
			*AffectedLaneScopeToString(M.AffectedLaneScope),
			M.AffectedLaneS,
			M.IncidentStartTime,
			M.IncidentStartFixedStep,
			M.ObjectDetectedTime,
			M.ObjectDetectedFixedStep,
			M.ObjectClearedTime,
			M.ObjectClearedFixedStep,
			M.TrafficDensityPercentAtDetection,
			M.NetworkDensityVehPerKmAtDetection,
			M.AffectedLaneDensityVehPerKmAtDetection,
			M.AffectedLaneVehiclesAtDetection,
			M.AffectedLaneLengthKmAtDetection,
			M.ActiveVehiclesAtDetection,
			M.VehiclesAffectedCount,
			*VehiclesText
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::ResolveIncidentIdFromSourceActor(
	AActor* SourceActor
) const
{
	if (!SourceActor)
	{
		return FString();
	}

	const TWeakObjectPtr<AActor> SourceKey(SourceActor);

	const FString* IncidentId =
		IncidentIdBySourceActor.Find(SourceKey);

	if (!IncidentId)
	{
		return FString();
	}

	return *IncidentId;
}

FTrafficFlowchartMetrics* UTrafficMetricsSubsystem::FindFlowchartMetricsBySourceActor(
	AActor* SourceActor
)
{
	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		return nullptr;
	}

	return FlowchartMetricsByIncidentId.Find(IncidentId);
}

FTrafficFlowchartMetrics& UTrafficMetricsSubsystem::FindOrCreateFlowchartMetrics(
	const FString& IncidentId
)
{
	FTrafficFlowchartMetrics* Existing =
		FlowchartMetricsByIncidentId.Find(IncidentId);

	if (Existing)
	{
		return *Existing;
	}

	FTrafficFlowchartMetrics NewMetrics;
	NewMetrics.IncidentId = IncidentId;

	FlowchartMetricsByIncidentId.Add(IncidentId, NewMetrics);

	return FlowchartMetricsByIncidentId[IncidentId];
}

void UTrafficMetricsSubsystem::RecalculateFlowchartDecisionStats(
	FTrafficFlowchartMetrics& FlowchartMetrics
) const
{
	FlowchartMetrics.DecisionCount = 0;
	FlowchartMetrics.CorrectDecisionCount = 0;
	FlowchartMetrics.WrongDecisionCount = 0;
	FlowchartMetrics.TotalDecisionTimeSec = 0.f;
	FlowchartMetrics.AverageDecisionTimeSec = 0.f;
	FlowchartMetrics.MaxDecisionTimeSec = 0.f;

	for (const FTrafficFlowchartDecisionMetric& Decision : FlowchartMetrics.Decisions)
	{
		if (Decision.DecisionSelectedTime < 0.f || Decision.DecisionTimeSec < 0.f)
		{
			continue;
		}

		FlowchartMetrics.DecisionCount++;

		if (Decision.bWasCorrect)
		{
			FlowchartMetrics.CorrectDecisionCount++;
		}
		else
		{
			FlowchartMetrics.WrongDecisionCount++;
		}

		FlowchartMetrics.TotalDecisionTimeSec += Decision.DecisionTimeSec;

		FlowchartMetrics.MaxDecisionTimeSec =
			FMath::Max(
				FlowchartMetrics.MaxDecisionTimeSec,
				Decision.DecisionTimeSec
			);
	}

	if (FlowchartMetrics.DecisionCount > 0)
	{
		FlowchartMetrics.AverageDecisionTimeSec =
			FlowchartMetrics.TotalDecisionTimeSec /
			static_cast<float>(FlowchartMetrics.DecisionCount);
	}
}

void UTrafficMetricsSubsystem::NotifyFlowchartActivated(
	AActor* SourceActor,
	FName FlowchartName
)
{
	if (!SourceActor)
	{
		return;
	}

	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No se ha encontrado incidencia para SourceActor=%s"),
			*GetNameSafe(SourceActor)
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	// Solo guardamos la primera activación.
	if (FlowchartMetrics.FlowchartActivatedTime < 0.f)
	{
		FlowchartMetrics.FlowchartActivatedTime =
			GetSimTimeSeconds();
	}

	FlowchartMetrics.FlowchartName = FlowchartName;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] ACTIVATED | IncidentId=%s | Flowchart=%s | Time=%.2f"),
		*IncidentId,
		*FlowchartName.ToString(),
		FlowchartMetrics.FlowchartActivatedTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartStepShown(
	AActor* SourceActor,
	FName StepId
)
{
	if (!SourceActor)
	{
		return;
	}

	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	FTrafficFlowchartDecisionMetric NewDecision;

	NewDecision.IncidentId = IncidentId;
	NewDecision.StepId = StepId;
	NewDecision.StepIndex = FlowchartMetrics.Decisions.Num() + 1;
	NewDecision.StepShownTime = GetSimTimeSeconds();
	NewDecision.DecisionSelectedTime = -1.f;
	NewDecision.DecisionTimeSec = -1.f;
	NewDecision.DecisionId = NAME_None;
	NewDecision.bWasCorrect = false;

	FlowchartMetrics.Decisions.Add(NewDecision);

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] STEP SHOWN | IncidentId=%s | Step=%s | Index=%d | Time=%.2f"),
		*IncidentId,
		*StepId.ToString(),
		NewDecision.StepIndex,
		NewDecision.StepShownTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartDecisionSelected(
	AActor* SourceActor,
	FName StepId,
	FName DecisionId,
	bool bWasCorrect
)
{
	if (!SourceActor)
	{
		return;
	}

	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	const float Now = GetSimTimeSeconds();

	FTrafficFlowchartDecisionMetric* TargetDecision = nullptr;

	// Buscamos desde el final para encontrar el último paso mostrado
	// que todavía no tiene decisión.
	for (int32 i = FlowchartMetrics.Decisions.Num() - 1; i >= 0; --i)
	{
		FTrafficFlowchartDecisionMetric& Candidate =
			FlowchartMetrics.Decisions[i];

		if (Candidate.StepId == StepId &&
			Candidate.DecisionSelectedTime < 0.f)
		{
			TargetDecision = &Candidate;
			break;
		}
	}

	// Si por algún motivo no se llamó antes a NotifyFlowchartStepShown,
	// creamos un paso sintético para no perder la decisión.
	if (!TargetDecision)
	{
		FTrafficFlowchartDecisionMetric NewDecision;

		NewDecision.IncidentId = IncidentId;
		NewDecision.StepId = StepId;
		NewDecision.StepIndex = FlowchartMetrics.Decisions.Num() + 1;
		NewDecision.StepShownTime = Now;

		FlowchartMetrics.Decisions.Add(NewDecision);

		TargetDecision =
			&FlowchartMetrics.Decisions.Last();
	}

	TargetDecision->DecisionSelectedTime = Now;
	TargetDecision->DecisionId = DecisionId;
	TargetDecision->bWasCorrect = bWasCorrect;

	TargetDecision->DecisionTimeSec =
		FMath::Max(
			0.f,
			TargetDecision->DecisionSelectedTime -
			TargetDecision->StepShownTime
		);

	RecalculateFlowchartDecisionStats(FlowchartMetrics);

	// También registramos que el operador ha hecho una acción.
	// Esto sirve para capturar la primera acción tras un cambio en campo.
	NotifyOperatorAction(SourceActor, DecisionId);

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] DECISION | IncidentId=%s | Step=%s | Decision=%s | Correct=%d | DecisionTime=%.2f"),
		*IncidentId,
		*StepId.ToString(),
		*DecisionId.ToString(),
		bWasCorrect ? 1 : 0,
		TargetDecision->DecisionTimeSec
	);
}

void UTrafficMetricsSubsystem::NotifyFieldChanged(AActor* SourceActor, FName FieldChangeType)
{
	if (!SourceActor)
	{
		return;
	}

	FString IncidentId;

	// Si hay un flujograma activo, el cambio de campo pertenece
	// a esa incidencia, aunque el actor que avisa sea otro objeto interno.
	if (!ActiveFlowchartIncidentId.IsEmpty())
	{
		IncidentId = ActiveFlowchartIncidentId;
	}
	else
	{
		IncidentId = ResolveIncidentIdFromSourceActor(SourceActor);
	}

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics* ExistingMetrics =
		FlowchartMetricsByIncidentId.Find(IncidentId);

	// Si no hay flujograma activo y tampoco existía una métrica de flujograma,
	// no creamos una fila vacía solo por un ObjectCleared.
	if (!ExistingMetrics && ActiveFlowchartIncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] FIELD CHANGED ignored because there is no active flowchart | Source=%s | Change=%s"),
			*GetNameSafe(SourceActor),
			*FieldChangeType.ToString()
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics = ExistingMetrics ? *ExistingMetrics : FindOrCreateFlowchartMetrics(IncidentId);

	FlowchartMetrics.LastFieldChangeType = FieldChangeType;
	FlowchartMetrics.FieldChangeTime = GetSimTimeSeconds();

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime = -1.f;
	FlowchartMetrics.FirstOperatorActionAfterFieldChangeName = NAME_None;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FIELD CHANGED | IncidentId=%s | Change=%s | Time=%.2f"),
		*IncidentId,
		*FieldChangeType.ToString(),
		FlowchartMetrics.FieldChangeTime
	);
}

void UTrafficMetricsSubsystem::NotifyOperatorAction(
	AActor* SourceActor,
	FName ActionName
)
{
	if (!SourceActor)
	{
		return;
	}

	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	// Si no ha habido cambio en campo, no medimos esta métrica.
	if (FlowchartMetrics.FieldChangeTime < 0.f)
	{
		return;
	}

	// Solo queremos la primera acción después del cambio.
	if (FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime >= 0.f)
	{
		return;
	}

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime =
		GetSimTimeSeconds();

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeName =
		ActionName;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FIRST ACTION AFTER FIELD CHANGE | IncidentId=%s | Action=%s | ReactionTime=%.2f"),
		*IncidentId,
		*ActionName.ToString(),
		FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime -
		FlowchartMetrics.FieldChangeTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartFinished(
	AActor* SourceActor,
	FName FlowchartName
)
{
	if (!SourceActor)
	{
		return;
	}

	const FString IncidentId =
		ResolveIncidentIdFromSourceActor(SourceActor);

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	if (FlowchartMetrics.FlowchartFinishedTime < 0.f)
	{
		FlowchartMetrics.FlowchartFinishedTime =
			GetSimTimeSeconds();
	}

	FlowchartMetrics.FlowchartName = FlowchartName;
	FlowchartMetrics.bFlowchartFinished = true;

	// También cuenta como acción del operador.
	NotifyOperatorAction(SourceActor, TEXT("FlowchartFinished"));

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FINISHED | IncidentId=%s | Flowchart=%s | Time=%.2f"),
		*IncidentId,
		*FlowchartName.ToString(),
		FlowchartMetrics.FlowchartFinishedTime
	);
}

void UTrafficMetricsSubsystem::GetAllFlowchartMetrics(
	TArray<FTrafficFlowchartMetrics>& OutMetrics
) const
{
	OutMetrics.Empty();

	for (const TPair<FString, FTrafficFlowchartMetrics>& Pair : FlowchartMetricsByIncidentId)
	{
		OutMetrics.Add(Pair.Value);
	}

	OutMetrics.Sort([](
		const FTrafficFlowchartMetrics& A,
		const FTrafficFlowchartMetrics& B)
	{
		return A.FlowchartActivatedTime < B.FlowchartActivatedTime;
	});
}

void UTrafficMetricsSubsystem::DumpFlowchartMetricsToLog() const
{
	UE_LOG(LogTemp, Warning, TEXT("========== FLOWCHART METRICS =========="));

	for (const TPair<FString, FTrafficFlowchartMetrics>& Pair : FlowchartMetricsByIncidentId)
	{
		const FTrafficFlowchartMetrics& M = Pair.Value;

		UE_LOG(LogTemp, Warning,
			TEXT("IncidentId=%s | Flowchart=%s | Activated=%.2f | Finished=%.2f | Decisions=%d | AvgDecision=%.2f | FieldChange=%s | FieldChangeTime=%.2f | FirstActionAfterFieldChange=%.2f"),
			*M.IncidentId,
			*M.FlowchartName.ToString(),
			M.FlowchartActivatedTime,
			M.FlowchartFinishedTime,
			M.DecisionCount,
			M.AverageDecisionTimeSec,
			*M.LastFieldChangeType.ToString(),
			M.FieldChangeTime,
			M.FirstOperatorActionAfterFieldChangeTime
		);

		for (const FTrafficFlowchartDecisionMetric& D : M.Decisions)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("    Step=%s | Decision=%s | StepShown=%.2f | Selected=%.2f | DecisionTime=%.2f | Correct=%d"),
				*D.StepId.ToString(),
				*D.DecisionId.ToString(),
				D.StepShownTime,
				D.DecisionSelectedTime,
				D.DecisionTimeSec,
				D.bWasCorrect ? 1 : 0
			);
		}
	}

	UE_LOG(LogTemp, Warning, TEXT("======================================="));
}

FString UTrafficMetricsSubsystem::BuildFlowchartSummaryMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("IncidentId,FlowchartName,ObjectDetectedTime,FlowchartActivatedTime,TimeObjectToFlowchartSec,FlowchartFinishedTime,TotalFlowchartTimeSec,ObjectClearedTime,TimeObjectClearedToFinishSec,LastFieldChangeType,FieldChangeTime,FirstOperatorActionAfterFieldChangeTime,FirstOperatorActionAfterFieldChangeName,TimeFieldChangeToActionSec,TimeFieldChangeToFinishSec,DecisionCount,CorrectDecisionCount,WrongDecisionCount,TotalDecisionTimeSec,AverageDecisionTimeSec,MaxDecisionTimeSec,bFlowchartFinished\n");

	for (const TPair<FString, FTrafficFlowchartMetrics>& Pair : FlowchartMetricsByIncidentId)
	{
		const FTrafficFlowchartMetrics& M = Pair.Value;

		const bool bHasRealFlowchartData =
			M.FlowchartActivatedTime >= 0.f ||
			M.FlowchartFinishedTime >= 0.f ||
			M.DecisionCount > 0 ||
			M.Decisions.Num() > 0 ||
			!M.FlowchartName.IsNone();

		if (!bHasRealFlowchartData)
		{
			continue;
		}

		const FTrafficIncidentBaseMetrics* Incident = BaseIncidentsById.Find(M.IncidentId);

		const float ObjectDetectedTime = Incident ? Incident->ObjectDetectedTime : -1.f;
		const float ObjectClearedTime = Incident ? Incident->ObjectClearedTime : -1.f;

		const float TimeObjectToFlowchart =
			(ObjectDetectedTime >= 0.f && M.FlowchartActivatedTime >= 0.f)
			? M.FlowchartActivatedTime - ObjectDetectedTime
			: -1.f;

		const float TotalFlowchartTime =
			(M.FlowchartActivatedTime >= 0.f && M.FlowchartFinishedTime >= 0.f)
			? M.FlowchartFinishedTime - M.FlowchartActivatedTime
			: -1.f;

		const float TimeObjectClearedToFinish =
			(ObjectClearedTime >= 0.f && M.FlowchartFinishedTime >= 0.f)
			? M.FlowchartFinishedTime - ObjectClearedTime
			: -1.f;

		const float TimeFieldChangeToAction =
			(M.FieldChangeTime >= 0.f &&
			 M.FirstOperatorActionAfterFieldChangeTime >= 0.f)
			? M.FirstOperatorActionAfterFieldChangeTime - M.FieldChangeTime
			: -1.f;

		const float TimeFieldChangeToFinish =
			(M.FieldChangeTime >= 0.f &&
			M.FlowchartFinishedTime >= 0.f)
			? M.FlowchartFinishedTime - M.FieldChangeTime
			: -1.f;

		CSV += FString::Printf(
			TEXT("%s,%s,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%s,%.3f,%.3f,%s,%.3f,%.3f,%d,%d,%d,%.3f,%.3f,%.3f,%d\n"),
			*M.IncidentId,
			*M.FlowchartName.ToString(),
			ObjectDetectedTime,
			M.FlowchartActivatedTime,
			TimeObjectToFlowchart,
			M.FlowchartFinishedTime,
			TotalFlowchartTime,
			ObjectClearedTime,
			TimeObjectClearedToFinish,
			*M.LastFieldChangeType.ToString(),
			M.FieldChangeTime,
			M.FirstOperatorActionAfterFieldChangeTime,
			*M.FirstOperatorActionAfterFieldChangeName.ToString(),
			TimeFieldChangeToAction,
			TimeFieldChangeToFinish,
			M.DecisionCount,
			M.CorrectDecisionCount,
			M.WrongDecisionCount,
			M.TotalDecisionTimeSec,
			M.AverageDecisionTimeSec,
			M.MaxDecisionTimeSec,
			M.bFlowchartFinished ? 1 : 0
		);
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::BuildFlowchartDecisionMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("IncidentId,FlowchartName,StepIndex,StepId,StepShownTime,DecisionSelectedTime,DecisionTimeSec,DecisionId,bWasCorrect\n");

	for (const TPair<FString, FTrafficFlowchartMetrics>& Pair : FlowchartMetricsByIncidentId)
	{
		const FTrafficFlowchartMetrics& M = Pair.Value;

		for (const FTrafficFlowchartDecisionMetric& D : M.Decisions)
		{
			if (D.DecisionSelectedTime < 0.f || D.DecisionTimeSec < 0.f)
			{
				continue;
			}
			
			CSV += FString::Printf(
				TEXT("%s,%s,%d,%s,%.3f,%.3f,%.3f,%s,%d\n"),
				*D.IncidentId,
				*M.FlowchartName.ToString(),
				D.StepIndex,
				*D.StepId.ToString(),
				D.StepShownTime,
				D.DecisionSelectedTime,
				D.DecisionTimeSec,
				*D.DecisionId.ToString(),
				D.bWasCorrect ? 1 : 0
			);
		}
	}

	return CSV;
}

FString UTrafficMetricsSubsystem::ResolveLatestIncidentIdForFlowchart() const
{
	if (!ActiveFlowchartIncidentId.IsEmpty())
	{
		return ActiveFlowchartIncidentId;
	}

	FString BestIncidentId;
	float BestStartTime = -BIG_NUMBER;

	// Primero buscamos la última incidencia cuyo flujograma no esté terminado.
	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		const FTrafficIncidentBaseMetrics& Incident = Pair.Value;

		const FTrafficFlowchartMetrics* FlowchartMetrics =
			FlowchartMetricsByIncidentId.Find(Incident.IncidentId);

		const bool bFlowchartFinished =
			FlowchartMetrics && FlowchartMetrics->bFlowchartFinished;

		if (bFlowchartFinished)
		{
			continue;
		}

		if (Incident.IncidentStartTime > BestStartTime)
		{
			BestStartTime = Incident.IncidentStartTime;
			BestIncidentId = Incident.IncidentId;
		}
	}

	// Si no hay ninguna sin terminar, usamos la última incidencia registrada.
	if (BestIncidentId.IsEmpty())
	{
		for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
		{
			const FTrafficIncidentBaseMetrics& Incident = Pair.Value;

			if (Incident.IncidentStartTime > BestStartTime)
			{
				BestStartTime = Incident.IncidentStartTime;
				BestIncidentId = Incident.IncidentId;
			}
		}
	}

	return BestIncidentId;
}

void UTrafficMetricsSubsystem::NotifyFlowchartActivatedLatest(FName FlowchartName)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No hay incidencia activa para activar flujograma.")
		);
		return;
	}

	ActiveFlowchartIncidentId = IncidentId;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] ACTIVE FLOWCHART INCIDENT SET | IncidentId=%s"),
		*ActiveFlowchartIncidentId
	);

	FTrafficFlowchartMetrics& FlowchartMetrics = FindOrCreateFlowchartMetrics(IncidentId);

	if (FlowchartMetrics.FlowchartActivatedTime < 0.f)
	{
		FlowchartMetrics.FlowchartActivatedTime = GetSimTimeSeconds();
	}

	FlowchartMetrics.FlowchartName = FlowchartName;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] ACTIVATED LATEST | IncidentId=%s | Flowchart=%s | Time=%.2f"),
		*IncidentId,
		*FlowchartName.ToString(),
		FlowchartMetrics.FlowchartActivatedTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartStepShownLatest(
	FName StepId
)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No hay incidencia activa para registrar paso.")
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	FTrafficFlowchartDecisionMetric NewDecision;

	NewDecision.IncidentId = IncidentId;
	NewDecision.StepId = StepId;
	NewDecision.StepIndex = FlowchartMetrics.Decisions.Num() + 1;
	NewDecision.StepShownTime = GetSimTimeSeconds();
	NewDecision.DecisionSelectedTime = -1.f;
	NewDecision.DecisionTimeSec = -1.f;
	NewDecision.DecisionId = NAME_None;
	NewDecision.bWasCorrect = false;

	FlowchartMetrics.Decisions.Add(NewDecision);

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] STEP SHOWN LATEST | IncidentId=%s | Step=%s | Index=%d | Time=%.2f"),
		*IncidentId,
		*StepId.ToString(),
		NewDecision.StepIndex,
		NewDecision.StepShownTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartDecisionSelectedLatest(
	FName StepId,
	FName DecisionId,
	bool bWasCorrect
)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No hay incidencia activa para registrar decision.")
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	const float Now = GetSimTimeSeconds();

	FTrafficFlowchartDecisionMetric* TargetDecision = nullptr;

	for (int32 i = FlowchartMetrics.Decisions.Num() - 1; i >= 0; --i)
	{
		FTrafficFlowchartDecisionMetric& Candidate =
			FlowchartMetrics.Decisions[i];

		if (Candidate.StepId == StepId &&
			Candidate.DecisionSelectedTime < 0.f)
		{
			TargetDecision = &Candidate;
			break;
		}
	}

	if (!TargetDecision)
	{
		FTrafficFlowchartDecisionMetric NewDecision;

		NewDecision.IncidentId = IncidentId;
		NewDecision.StepId = StepId;
		NewDecision.StepIndex = FlowchartMetrics.Decisions.Num() + 1;
		NewDecision.StepShownTime = Now;

		FlowchartMetrics.Decisions.Add(NewDecision);

		TargetDecision = &FlowchartMetrics.Decisions.Last();
	}

	TargetDecision->DecisionSelectedTime = Now;
	TargetDecision->DecisionId = DecisionId;
	TargetDecision->bWasCorrect = bWasCorrect;

	TargetDecision->DecisionTimeSec =
		FMath::Max(
			0.f,
			TargetDecision->DecisionSelectedTime -
			TargetDecision->StepShownTime
		);

	RecalculateFlowchartDecisionStats(FlowchartMetrics);

	NotifyOperatorActionLatest(DecisionId);

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] DECISION LATEST | IncidentId=%s | Step=%s | Decision=%s | Correct=%d | DecisionTime=%.2f"),
		*IncidentId,
		*StepId.ToString(),
		*DecisionId.ToString(),
		bWasCorrect ? 1 : 0,
		TargetDecision->DecisionTimeSec
	);
}

void UTrafficMetricsSubsystem::NotifyOperatorActionLatest(
	FName ActionName
)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	if (FlowchartMetrics.FieldChangeTime < 0.f)
	{
		return;
	}

	if (FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime >= 0.f)
	{
		return;
	}

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime =
		GetSimTimeSeconds();

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeName =
		ActionName;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FIRST ACTION AFTER FIELD CHANGE LATEST | IncidentId=%s | Action=%s | ReactionTime=%.2f"),
		*IncidentId,
		*ActionName.ToString(),
		FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime -
		FlowchartMetrics.FieldChangeTime
	);
}

void UTrafficMetricsSubsystem::NotifyFlowchartFinishedLatest(FName FlowchartName)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No hay incidencia activa para finalizar flujograma.")
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics = FindOrCreateFlowchartMetrics(IncidentId);

	if (FlowchartMetrics.FlowchartFinishedTime < 0.f)
	{
		FlowchartMetrics.FlowchartFinishedTime = GetSimTimeSeconds();
	}

	FlowchartMetrics.FlowchartName = FlowchartName;

	// También cuenta como acción del operador.
	// Lo hacemos antes de marcar como finalizado y limpiar la incidencia activa.
	NotifyOperatorActionLatest(TEXT("FlowchartFinished"));

	FlowchartMetrics.bFlowchartFinished = true;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FINISHED LATEST | IncidentId=%s | Flowchart=%s | Time=%.2f"),
		*IncidentId,
		*FlowchartName.ToString(),
		FlowchartMetrics.FlowchartFinishedTime
	);

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] ACTIVE FLOWCHART INCIDENT CLEARED | IncidentId=%s"),
		*IncidentId
	);

	// Liberamos la incidencia activa para que el siguiente flujograma
	// pueda engancharse a otra incidencia nueva.
	ActiveFlowchartIncidentId.Empty();
}

FString UTrafficMetricsSubsystem::ResolveLatestIncidentIdForInitialReaction() const
{
	// Si ya hay un flujograma activo, usamos la misma incidencia.
	// Así mantenemos todo asociado a la misma INC.
	if (!ActiveFlowchartIncidentId.IsEmpty())
	{
		return ActiveFlowchartIncidentId;
	}

	FString BestIncidentId;
	float BestTime = -BIG_NUMBER;

	// Primero intentamos buscar una incidencia todavía no cerrada.
	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		const FTrafficIncidentBaseMetrics& Incident = Pair.Value;

		if (Incident.ObjectClearedTime >= 0.f)
		{
			continue;
		}

		const float CandidateTime =
			Incident.ObjectDetectedTime >= 0.f
			? Incident.ObjectDetectedTime
			: Incident.IncidentStartTime;

		if (CandidateTime > BestTime)
		{
			BestTime = CandidateTime;
			BestIncidentId = Incident.IncidentId;
		}
	}

	return BestIncidentId;
}

FTrafficInitialReactionMetrics& UTrafficMetricsSubsystem::FindOrCreateInitialReactionMetrics(
	const FString& IncidentId
)
{
	FTrafficInitialReactionMetrics* Existing =
		InitialReactionMetricsByIncidentId.Find(IncidentId);

	if (Existing)
	{
		return *Existing;
	}

	FTrafficInitialReactionMetrics NewMetrics;
	NewMetrics.IncidentId = IncidentId;

	const FTrafficIncidentBaseMetrics* Incident =
		BaseIncidentsById.Find(IncidentId);

	if (Incident)
	{
		NewMetrics.IncidentDetectedTime =
			Incident->ObjectDetectedTime >= 0.f
			? Incident->ObjectDetectedTime
			: Incident->IncidentStartTime;
	}
	else
	{
		NewMetrics.IncidentDetectedTime = GetSimTimeSeconds();
	}

	InitialReactionMetricsByIncidentId.Add(IncidentId, NewMetrics);

	return InitialReactionMetricsByIncidentId[IncidentId];
}

void UTrafficMetricsSubsystem::RefreshInitialReactionDerivedTimes(
	FTrafficInitialReactionMetrics& Metrics
) const
{
	const float BaseTime = Metrics.IncidentDetectedTime;

	Metrics.TimeToFirstInteractionSec =
		BaseTime >= 0.f && Metrics.FirstInteractionTime >= 0.f
		? FMath::Max(0.f, Metrics.FirstInteractionTime - BaseTime)
		: -1.f;

	Metrics.TimeToCorrectPanelSec =
		BaseTime >= 0.f && Metrics.CorrectPanelOpenedTime >= 0.f
		? FMath::Max(0.f, Metrics.CorrectPanelOpenedTime - BaseTime)
		: -1.f;

	Metrics.TimeToIncidentSelectionSec =
		BaseTime >= 0.f && Metrics.IncidentSelectedTime >= 0.f
		? FMath::Max(0.f, Metrics.IncidentSelectedTime - BaseTime)
		: -1.f;

	Metrics.TimeToFirstActionSec =
		BaseTime >= 0.f && Metrics.FirstActionTime >= 0.f
		? FMath::Max(0.f, Metrics.FirstActionTime - BaseTime)
		: -1.f;

	Metrics.TimeToFirstValidActionSec =
		BaseTime >= 0.f && Metrics.FirstValidActionTime >= 0.f
		? FMath::Max(0.f, Metrics.FirstValidActionTime - BaseTime)
		: -1.f;
}

void UTrafficMetricsSubsystem::NotifyInitialInteractionLatest(
	FName InteractionName
)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No hay incidencia activa para primera interaccion.")
		);
		return;
	}

	FTrafficInitialReactionMetrics& Metrics =
		FindOrCreateInitialReactionMetrics(IncidentId);

	if (Metrics.FirstInteractionTime < 0.f)
	{
		Metrics.FirstInteractionTime = GetSimTimeSeconds();
		Metrics.FirstInteractionName = InteractionName;

		RefreshInitialReactionDerivedTimes(Metrics);

		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] FIRST INTERACTION | IncidentId=%s | Interaction=%s | Time=%.2f | Reaction=%.2f"),
			*IncidentId,
			*InteractionName.ToString(),
			Metrics.FirstInteractionTime,
			Metrics.TimeToFirstInteractionSec
		);
	}
}

void UTrafficMetricsSubsystem::NotifyCorrectPanelOpenedLatest(
	FName PanelName
)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No hay incidencia activa para panel correcto.")
		);
		return;
	}

	FTrafficInitialReactionMetrics& Metrics =
		FindOrCreateInitialReactionMetrics(IncidentId);

	const float Now = GetSimTimeSeconds();

	// Si abrir el panel correcto es la primera interacción, también lo registramos.
	if (Metrics.FirstInteractionTime < 0.f)
	{
		Metrics.FirstInteractionTime = Now;
		Metrics.FirstInteractionName = PanelName;
	}

	if (Metrics.CorrectPanelOpenedTime < 0.f)
	{
		Metrics.CorrectPanelOpenedTime = Now;
		Metrics.CorrectPanelName = PanelName;

		RefreshInitialReactionDerivedTimes(Metrics);

		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] CORRECT PANEL OPENED | IncidentId=%s | Panel=%s | Time=%.2f | Reaction=%.2f"),
			*IncidentId,
			*PanelName.ToString(),
			Metrics.CorrectPanelOpenedTime,
			Metrics.TimeToCorrectPanelSec
		);
	}
}

void UTrafficMetricsSubsystem::NotifyIncidentSelectedLatest(
	FName SelectedIncidentName,
	bool bIsCorrectSelection
)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No hay incidencia activa para seleccion de incidencia.")
		);
		return;
	}

	FTrafficInitialReactionMetrics& Metrics =
		FindOrCreateInitialReactionMetrics(IncidentId);

	const float Now = GetSimTimeSeconds();

	// Si seleccionar la incidencia es la primera interacción, también lo registramos.
	if (Metrics.FirstInteractionTime < 0.f)
	{
		Metrics.FirstInteractionTime = Now;
		Metrics.FirstInteractionName = SelectedIncidentName;
	}

	if (Metrics.IncidentSelectedTime < 0.f)
	{
		Metrics.IncidentSelectedTime = Now;
		Metrics.SelectedIncidentName = SelectedIncidentName;
		Metrics.bIncidentSelectionCorrect = bIsCorrectSelection;

		RefreshInitialReactionDerivedTimes(Metrics);

		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] INCIDENT SELECTED | IncidentId=%s | Selected=%s | Correct=%d | Time=%.2f | Reaction=%.2f"),
			*IncidentId,
			*SelectedIncidentName.ToString(),
			bIsCorrectSelection ? 1 : 0,
			Metrics.IncidentSelectedTime,
			Metrics.TimeToIncidentSelectionSec
		);
	}
}

void UTrafficMetricsSubsystem::NotifyInitialActionLatest(FName ActionName, bool bIsValidAction)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No hay incidencia activa para accion inicial.")
		);
		return;
	}

	FTrafficInitialReactionMetrics& Metrics =
		FindOrCreateInitialReactionMetrics(IncidentId);

	const float Now = GetSimTimeSeconds();

	// Si la acción es la primera interacción, también lo registramos.
	if (Metrics.FirstInteractionTime < 0.f)
	{
		Metrics.FirstInteractionTime = Now;
		Metrics.FirstInteractionName = ActionName;
	}

	// Primera acción, válida o no.
	if (Metrics.FirstActionTime < 0.f)
	{
		Metrics.FirstActionTime = Now;
		Metrics.FirstActionName = ActionName;
		Metrics.bFirstActionWasValid = bIsValidAction;
	}

	// Primera acción válida.
	if (bIsValidAction && Metrics.FirstValidActionTime < 0.f)
	{
		Metrics.FirstValidActionTime = Now;
		Metrics.FirstValidActionName = ActionName;
	}

	RefreshInitialReactionDerivedTimes(Metrics);

	UE_LOG(LogTemp, Warning,
		TEXT("[InitialReactionMetrics] INITIAL ACTION | IncidentId=%s | Action=%s | Valid=%d | FirstActionTime=%.2f | FirstValidActionTime=%.2f"),
		*IncidentId,
		*ActionName.ToString(),
		bIsValidAction ? 1 : 0,
		Metrics.FirstActionTime,
		Metrics.FirstValidActionTime
	);
}

void UTrafficMetricsSubsystem::NotifyInitialActionAutoLatest(FName ActionName)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No hay incidencia activa para accion inicial automatica.")
		);
		return;
	}

	const FTrafficIncidentBaseMetrics* Incident =
		BaseIncidentsById.Find(IncidentId);

	if (!Incident)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[InitialReactionMetrics] No se encuentra la incidencia base para validar accion | IncidentId=%s | Action=%s"),
			*IncidentId,
			*ActionName.ToString()
		);
		return;
	}

	const bool bIsValidAction =
		IsInitialActionValidForIncident(ActionName, *Incident);

	UE_LOG(LogTemp, Warning,
		TEXT("[InitialReactionMetrics] AUTO VALIDATE ACTION | IncidentId=%s | Action=%s | LaneScope=%s | Valid=%d"),
		*IncidentId,
		*ActionName.ToString(),
		*AffectedLaneScopeToString(Incident->AffectedLaneScope),
		bIsValidAction ? 1 : 0
	);

	NotifyInitialActionLatest(ActionName, bIsValidAction);
}

void UTrafficMetricsSubsystem::GetAllInitialReactionMetrics(
	TArray<FTrafficInitialReactionMetrics>& OutMetrics
) const
{
	OutMetrics.Empty();

	for (const TPair<FString, FTrafficInitialReactionMetrics>& Pair : InitialReactionMetricsByIncidentId)
	{
		OutMetrics.Add(Pair.Value);
	}

	OutMetrics.Sort([](
		const FTrafficInitialReactionMetrics& A,
		const FTrafficInitialReactionMetrics& B)
	{
		return A.IncidentDetectedTime < B.IncidentDetectedTime;
	});
}

void UTrafficMetricsSubsystem::DumpInitialReactionMetricsToLog() const
{
	UE_LOG(LogTemp, Warning, TEXT("========== INITIAL REACTION METRICS =========="));

	for (const TPair<FString, FTrafficInitialReactionMetrics>& Pair : InitialReactionMetricsByIncidentId)
	{
		const FTrafficInitialReactionMetrics& M = Pair.Value;

		UE_LOG(LogTemp, Warning,
			TEXT("IncidentId=%s | Detected=%.2f | FirstInteraction=%.2f (%.2f) | CorrectPanel=%.2f (%.2f) | IncidentSelected=%.2f (%.2f) | FirstAction=%.2f (%.2f) | FirstValidAction=%.2f (%.2f)"),
			*M.IncidentId,
			M.IncidentDetectedTime,
			M.FirstInteractionTime,
			M.TimeToFirstInteractionSec,
			M.CorrectPanelOpenedTime,
			M.TimeToCorrectPanelSec,
			M.IncidentSelectedTime,
			M.TimeToIncidentSelectionSec,
			M.FirstActionTime,
			M.TimeToFirstActionSec,
			M.FirstValidActionTime,
			M.TimeToFirstValidActionSec
		);
	}

	UE_LOG(LogTemp, Warning, TEXT("=============================================="));
}

FString UTrafficMetricsSubsystem::BuildInitialReactionMetricsCSV() const
{
	FString CSV;

	CSV += TEXT("IncidentId,IncidentDetectedTime,FirstInteractionTime,TimeToFirstInteractionSec,FirstInteractionName,CorrectPanelOpenedTime,TimeToCorrectPanelSec,CorrectPanelName,IncidentSelectedTime,TimeToIncidentSelectionSec,SelectedIncidentName,bIncidentSelectionCorrect,FirstActionTime,TimeToFirstActionSec,FirstActionName,bFirstActionWasValid,FirstValidActionTime,TimeToFirstValidActionSec,FirstValidActionName\n");

	for (const TPair<FString, FTrafficInitialReactionMetrics>& Pair : InitialReactionMetricsByIncidentId)
	{
		const FTrafficInitialReactionMetrics& M = Pair.Value;

		const bool bHasAnyInitialReactionData =
			M.FirstInteractionTime >= 0.f ||
			M.CorrectPanelOpenedTime >= 0.f ||
			M.IncidentSelectedTime >= 0.f ||
			M.FirstActionTime >= 0.f ||
			M.FirstValidActionTime >= 0.f;

		if (!bHasAnyInitialReactionData)
		{
			continue;
		}

		CSV += FString::Printf(
			TEXT("%s,%.3f,%.3f,%.3f,%s,%.3f,%.3f,%s,%.3f,%.3f,%s,%d,%.3f,%.3f,%s,%d,%.3f,%.3f,%s\n"),
			*M.IncidentId,
			M.IncidentDetectedTime,

			M.FirstInteractionTime,
			M.TimeToFirstInteractionSec,
			*M.FirstInteractionName.ToString(),

			M.CorrectPanelOpenedTime,
			M.TimeToCorrectPanelSec,
			*M.CorrectPanelName.ToString(),

			M.IncidentSelectedTime,
			M.TimeToIncidentSelectionSec,
			*M.SelectedIncidentName.ToString(),
			M.bIncidentSelectionCorrect ? 1 : 0,

			M.FirstActionTime,
			M.TimeToFirstActionSec,
			*M.FirstActionName.ToString(),
			M.bFirstActionWasValid ? 1 : 0,

			M.FirstValidActionTime,
			M.TimeToFirstValidActionSec,
			*M.FirstValidActionName.ToString()
		);
	}

	return CSV;
}

void UTrafficMetricsSubsystem::SetIncidentAffectedLaneScopeLatest(
	ETrafficIncidentAffectedLaneScope NewScope
)
{
	const FString IncidentId =
		ResolveLatestIncidentIdForInitialReaction();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[IncidentMetrics] No hay incidencia activa para actualizar AffectedLaneScope.")
		);
		return;
	}

	FTrafficIncidentBaseMetrics* Incident =
		BaseIncidentsById.Find(IncidentId);

	if (!Incident)
	{
		return;
	}

	Incident->AffectedLaneScope = NewScope;

	UE_LOG(LogTemp, Warning,
		TEXT("[IncidentMetrics] AFFECTED LANE SCOPE UPDATED | IncidentId=%s | Scope=%s"),
		*IncidentId,
		*AffectedLaneScopeToString(NewScope)
	);
}

float UTrafficMetricsSubsystem::ComputeDensityVehPerKmForLanes(
    const TArray<ASplineRoad*>& Lanes,
    int32& OutVehicleCount,
    float& OutTotalLengthKm
) const
{
    OutVehicleCount = 0;
    OutTotalLengthKm = 0.f;

    TSet<ASplineRoad*> UniqueLanes;

    for (ASplineRoad* Lane : Lanes)
    {
        if (!Lane || !Lane->Spline || !Lane->VehicleList)
        {
            continue;
        }

        UniqueLanes.Add(Lane);
    }

    for (ASplineRoad* Lane : UniqueLanes)
    {
        // Fuerza a tener la lista ordenada/actualizada antes de leer.
        Lane->VehicleList->UpdateAndSort();

        const int32 VehicleCount = Lane->VehicleList->GetVehicleCount();
        const float LaneLengthKm = Lane->Spline->GetSplineLength() / 100000.f;

        OutVehicleCount += VehicleCount;
        OutTotalLengthKm += LaneLengthKm;
    }

    if (OutTotalLengthKm <= 0.f)
    {
        return 0.f;
    }

    return static_cast<float>(OutVehicleCount) / OutTotalLengthKm;
}

float UTrafficMetricsSubsystem::ComputeNetworkDensityVehPerKm(
    int32& OutVehicleCount,
    float& OutTotalLengthKm
) const
{
    OutVehicleCount = 0;
    OutTotalLengthKm = 0.f;

    UWorld* World = GetWorld();
    if (!World)
    {
        return 0.f;
    }

    UGameInstance* GI = World->GetGameInstance();
    if (!GI)
    {
        return 0.f;
    }

    URoadNetworkSubsystem* RoadNetwork =
        GI->GetSubsystem<URoadNetworkSubsystem>();

    if (!RoadNetwork)
    {
        return 0.f;
    }

    TArray<ASplineRoad*> Lanes;

    const TArray<TWeakObjectPtr<ASplineRoad>>& RegisteredLanes =
        RoadNetwork->GetRegisteredLanes();

    for (const TWeakObjectPtr<ASplineRoad>& LanePtr : RegisteredLanes)
    {
        if (ASplineRoad* Lane = LanePtr.Get())
        {
            Lanes.Add(Lane);
        }
    }

    return ComputeDensityVehPerKmForLanes(
        Lanes,
        OutVehicleCount,
        OutTotalLengthKm
    );
}

void UTrafficMetricsSubsystem::BuildAffectedLaneSetForIncident(
    const FTrafficIncidentBaseMetrics& Incident,
    TArray<ASplineRoad*>& OutLanes
) const
{
    OutLanes.Empty();

    const TWeakObjectPtr<ASplineRoad>* LanePtr =
        IncidentLaneById.Find(Incident.IncidentId);

    if (!LanePtr || !LanePtr->IsValid())
    {
        return;
    }

    ASplineRoad* Lane = LanePtr->Get();
    if (!Lane)
    {
        return;
    }

    if (Incident.AffectedLaneScope == ETrafficIncidentAffectedLaneScope::Both)
    {
        OutLanes.Add(Lane);

        if (Lane->LeftParallel)
        {
            OutLanes.Add(Lane->LeftParallel);
        }

        if (Lane->RightParallel)
        {
            OutLanes.Add(Lane->RightParallel);
        }

        return;
    }

    // Left, Right o Unknown: de momento se calcula sobre el carril concreto.
    OutLanes.Add(Lane);
}

void UTrafficMetricsSubsystem::FillIncidentDetectionSnapshot(
    FTrafficIncidentBaseMetrics& Incident
)
{
    // Densidad configurada/promedio de SpawnAreas.
    // La mantenemos porque ya la tienes, pero no sustituye a veh/km real.
    Incident.TrafficDensityPercentAtDetection =
        ComputeTrafficDensityPercent();

    // Vehículos activos exactos en ese instante.
    Incident.ActiveVehiclesAtDetection =
        CountActiveTrafficVehicles();

    int32 NetworkVehicleCount = 0;
    float NetworkLengthKm = 0.f;

    Incident.NetworkDensityVehPerKmAtDetection =
        ComputeNetworkDensityVehPerKm(
            NetworkVehicleCount,
            NetworkLengthKm
        );

    TArray<ASplineRoad*> AffectedLanes;
    BuildAffectedLaneSetForIncident(Incident, AffectedLanes);

    int32 AffectedLaneVehicleCount = 0;
    float AffectedLaneLengthKm = 0.f;

    Incident.AffectedLaneDensityVehPerKmAtDetection =
        ComputeDensityVehPerKmForLanes(
            AffectedLanes,
            AffectedLaneVehicleCount,
            AffectedLaneLengthKm
        );

    Incident.AffectedLaneVehiclesAtDetection =
        AffectedLaneVehicleCount;

    Incident.AffectedLaneLengthKmAtDetection =
        AffectedLaneLengthKm;
}

void UTrafficMetricsSubsystem::NotifyVehicleAffectedByIncident(ATrafficCar* Car, AActor* SourceActor, float DistanceToIncidentCm)
{
    if (!Car || !SourceActor)
    {
        return;
    }

    FTrafficIncidentBaseMetrics* Incident = FindIncidentByAnyActor(SourceActor);

    if (!Incident)
    {
        return;
    }

    const FString VehicleName = GetNameSafe(Car);

    if (!Incident->AffectedVehicleNames.Contains(VehicleName))
    {
        Incident->AffectedVehicleNames.Add(VehicleName);
        Incident->VehiclesAffectedCount =
            Incident->AffectedVehicleNames.Num();

        UE_LOG(LogTemp, Warning,
            TEXT("[IncidentMetrics] VEHICLE AFFECTED | Id=%s | Vehicle=%s | Count=%d | Distance=%.1f cm"),
            *Incident->IncidentId,
            *VehicleName,
            Incident->VehiclesAffectedCount,
            DistanceToIncidentCm
        );
    }
}

FString UTrafficMetricsSubsystem::StartAccidentIncident(
    AActor* AccidentSourceActor,
    const TArray<ATrafficCar*>& AccidentCars,
    ASplineRoad* AffectedLane,
    float AffectedLaneS
)
{
    if (!AccidentSourceActor)
    {
        return FString();
    }

    FString IncidentId = StartIncident(
        AccidentSourceActor,
        ETrafficIncidentType::Accident,
        AffectedLane,
        AffectedLaneS
    );

    if (IncidentId.IsEmpty())
    {
        return FString();
    }

    for (ATrafficCar* AccidentCar : AccidentCars)
    {
        if (!AccidentCar)
        {
            continue;
        }

        LinkBlockingActorToIncident(
            AccidentSourceActor,
            AccidentCar
        );
    }

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] ACCIDENT STARTED | Id=%s | Anchor=%s | Cars=%d | Lane=%s | S=%.1f"),
        *IncidentId,
        *GetNameSafe(AccidentSourceActor),
        AccidentCars.Num(),
        *GetNameSafe(AffectedLane),
        AffectedLaneS
    );

    return IncidentId;
}

void UTrafficMetricsSubsystem::LinkBlockingActorToIncident(
    AActor* IncidentSourceActor,
    AActor* BlockingActor
)
{
    if (!IncidentSourceActor || !BlockingActor)
    {
        return;
    }

    const TWeakObjectPtr<AActor> SourceKey(IncidentSourceActor);

    FString* IncidentId = IncidentIdBySourceActor.Find(SourceKey);

    if (!IncidentId)
    {
        return;
    }

    const TWeakObjectPtr<AActor> BlockingKey(BlockingActor);

    IncidentIdByBlockingActor.Add(BlockingKey, *IncidentId);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] LINK BLOCKING ACTOR | IncidentId=%s | Source=%s | BlockingActor=%s"),
        **IncidentId,
        *GetNameSafe(IncidentSourceActor),
        *GetNameSafe(BlockingActor)
    );
}

FTrafficIncidentBaseMetrics* UTrafficMetricsSubsystem::FindIncidentByAnyActor(
    AActor* Actor
)
{
    if (!Actor)
    {
        return nullptr;
    }

    const TWeakObjectPtr<AActor> ActorKey(Actor);

    if (FString* IncidentId = IncidentIdBySourceActor.Find(ActorKey))
    {
        return BaseIncidentsById.Find(*IncidentId);
    }

    if (FString* IncidentId = IncidentIdByBlockingActor.Find(ActorKey))
    {
        return BaseIncidentsById.Find(*IncidentId);
    }

    return nullptr;
}

FString UTrafficMetricsSubsystem::NormalizeScadaCode(
    const FString& InCode) const
{
    return InCode.TrimStartAndEnd().ToUpper();
}

void UTrafficMetricsSubsystem::RegisterScadaIncidentSource(
    const FString& ScadaCode,
    AActor* SourceActor)
{
    const FString Code = NormalizeScadaCode(ScadaCode);

    if (Code.IsEmpty())
    {
        return;
    }

    if (!IsValid(SourceActor))
    {
        ScadaIncidentSourceByCode.Remove(Code);

        UE_LOG(LogTemp, Warning,
            TEXT("[IncidentMetrics] SCADA REGISTER FAILED | Code=%s | Actor=None"),
            *Code);

        return;
    }

    ScadaIncidentSourceByCode.Add(Code, SourceActor);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] SCADA REGISTER | Code=%s | Actor=%s"),
        *Code,
        *GetNameSafe(SourceActor));
}

AActor* UTrafficMetricsSubsystem::GetScadaIncidentSourceForCode(
    const FString& ScadaCode) const
{
    const FString Code = NormalizeScadaCode(ScadaCode);

    const TWeakObjectPtr<AActor>* Found =
        ScadaIncidentSourceByCode.Find(Code);

    if (!Found)
    {
        return nullptr;
    }

    return Found->Get();
}

bool UTrafficMetricsSubsystem::NotifyScadaIncidentDetectedByCode(
    const FString& ScadaCode)
{
    const FString Code = NormalizeScadaCode(ScadaCode);

    AActor* SourceActor =
        GetScadaIncidentSourceForCode(Code);

    if (!IsValid(SourceActor))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("[IncidentMetrics] SCADA DETECT FAILED | Code=%s | Actor=None"),
            *Code);

        return false;
    }

    ActiveScadaIncidentSourceActor = SourceActor;
    ActiveScadaIncidentCode = Code;

    MarkObjectDetected(SourceActor);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] SCADA DETECT | Code=%s | Actor=%s"),
        *Code,
        *GetNameSafe(SourceActor));

    return true;
}

bool UTrafficMetricsSubsystem::NotifyActiveScadaIncidentCleared()
{
    AActor* SourceActor =
        ActiveScadaIncidentSourceActor.Get();

    if (!IsValid(SourceActor))
    {
        UE_LOG(LogTemp, Warning,
            TEXT("[IncidentMetrics] SCADA CLEAR FAILED | ActiveCode=%s | Actor=None"),
            *ActiveScadaIncidentCode);

        return false;
    }

    MarkObjectCleared(SourceActor);

    UE_LOG(LogTemp, Warning,
        TEXT("[IncidentMetrics] SCADA CLEAR | Code=%s | Actor=%s"),
        *ActiveScadaIncidentCode,
        *GetNameSafe(SourceActor));

    ActiveScadaIncidentSourceActor.Reset();
    ActiveScadaIncidentCode.Empty();

    return true;
}

void UTrafficMetricsSubsystem::NotifyFieldChangedLatest(FName FieldChangeType)
{
	const FString IncidentId = ResolveLatestIncidentIdForFlowchart();

	if (IncidentId.IsEmpty())
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[FlowchartMetrics] No hay incidencia activa para registrar cambio en campo | Change=%s"),
			*FieldChangeType.ToString()
		);
		return;
	}

	FTrafficFlowchartMetrics& FlowchartMetrics =
		FindOrCreateFlowchartMetrics(IncidentId);

	FlowchartMetrics.LastFieldChangeType = FieldChangeType;
	FlowchartMetrics.FieldChangeTime = GetSimTimeSeconds();

	FlowchartMetrics.FirstOperatorActionAfterFieldChangeTime = -1.f;
	FlowchartMetrics.FirstOperatorActionAfterFieldChangeName = NAME_None;

	UE_LOG(LogTemp, Warning,
		TEXT("[FlowchartMetrics] FIELD CHANGED LATEST | IncidentId=%s | Change=%s | Time=%.2f"),
		*IncidentId,
		*FieldChangeType.ToString(),
		FlowchartMetrics.FieldChangeTime
	);
}

namespace
{
	FString StepIdToReadableText(const FName StepId)
	{
		const FString Step = StepId.ToString();

		if (Step == TEXT("TRA03_D01_AfeccionTrafico"))
		{
			return TEXT("¿Hay afección al tráfico?");
		}

		if (Step == TEXT("TRA03_D02_AfectaAmbosCarriles"))
		{
			return TEXT("¿Afecta a ambos carriles?");
		}

		if (Step == TEXT("TRA03_D03_CarrilDerecho"))
		{
			return TEXT("¿Está afectado el carril derecho?");
		}

		return Step;
	}

	FString FieldChangeToReadableText(const FName FieldChangeType)
	{
		const FString Change = FieldChangeType.ToString();

		if (Change == TEXT("ViaLibre"))
		{
			return TEXT("Vía libre");
		}

		if (Change == TEXT("ObjectCleared"))
		{
			return TEXT("Objeto retirado");
		}

		if (Change == TEXT("LaneOpened"))
		{
			return TEXT("Carril abierto");
		}

		if (Change == TEXT("TrafficResumed"))
		{
			return TEXT("Tráfico reanudado");
		}

		if (Change.IsEmpty() || Change == TEXT("None"))
		{
			return TEXT("Sin cambio registrado");
		}

		return Change;
	}
}

FString UTrafficMetricsSubsystem::GetMetricsOutputDirectory() const
{
	return FPaths::ConvertRelativePathToFull(
		FPaths::ProjectSavedDir() / TEXT("TrafficMetrics")
	);
}

bool UTrafficMetricsSubsystem::OpenMetricsOutputDirectory()
{
	const FString Directory = GetMetricsOutputDirectory();

	IPlatformFile& PlatformFile =
		FPlatformFileManager::Get().GetPlatformFile();

	if (!PlatformFile.DirectoryExists(*Directory))
	{
		PlatformFile.CreateDirectoryTree(*Directory);
	}

	FPlatformProcess::ExploreFolder(*Directory);
	return true;
}

void UTrafficMetricsSubsystem::GetDashboardIncidentRows(
	TArray<FTrafficDashboardIncidentRow>& OutRows
) const
{
	OutRows.Empty();

	for (const TPair<FString, FTrafficIncidentBaseMetrics>& Pair : BaseIncidentsById)
	{
		const FTrafficIncidentBaseMetrics& Incident = Pair.Value;

		FTrafficDashboardIncidentRow Row;

		Row.IncidentId = Incident.IncidentId;
		Row.IncidentTypeText = IncidentTypeToString(Incident.IncidentType);
		Row.AffectedLaneText = AffectedLaneScopeToString(Incident.AffectedLaneScope);

		Row.IncidentStartTime = Incident.IncidentStartTime;
		Row.ObjectDetectedTime = Incident.ObjectDetectedTime;
		Row.ObjectClearedTime = Incident.ObjectClearedTime;

		Row.DetectionDelaySec =
			Incident.IncidentStartTime >= 0.f &&
			Incident.ObjectDetectedTime >= 0.f
			? FMath::Max(0.f, Incident.ObjectDetectedTime - Incident.IncidentStartTime)
			: -1.f;

		Row.IncidentDurationSec =
			Incident.IncidentStartTime >= 0.f &&
			Incident.ObjectClearedTime >= 0.f
			? FMath::Max(0.f, Incident.ObjectClearedTime - Incident.IncidentStartTime)
			: -1.f;

		Row.ConfiguredTrafficDensityPercent =
			Incident.TrafficDensityPercentAtDetection;

		Row.NetworkDensityVehPerKm =
			Incident.NetworkDensityVehPerKmAtDetection;

		Row.ActiveVehiclesAtDetection =
			Incident.ActiveVehiclesAtDetection;

		Row.VehiclesAffectedCount =
			Incident.VehiclesAffectedCount;

		const FTrafficFlowchartMetrics* Flowchart =
			FlowchartMetricsByIncidentId.Find(Incident.IncidentId);

		if (Flowchart)
		{
			Row.FlowchartName = Flowchart->FlowchartName.ToString();
			Row.bFlowchartFinished = Flowchart->bFlowchartFinished;
			Row.FlowchartStatusText =
				Flowchart->bFlowchartFinished
				? TEXT("Finalizado")
				: TEXT("No finalizado");

			Row.TimeObjectToFlowchartSec =
				Incident.ObjectDetectedTime >= 0.f &&
				Flowchart->FlowchartActivatedTime >= 0.f
				? FMath::Max(0.f, Flowchart->FlowchartActivatedTime - Incident.ObjectDetectedTime)
				: -1.f;

			Row.TotalFlowchartTimeSec =
				Flowchart->FlowchartActivatedTime >= 0.f &&
				Flowchart->FlowchartFinishedTime >= 0.f
				? FMath::Max(0.f, Flowchart->FlowchartFinishedTime - Flowchart->FlowchartActivatedTime)
				: -1.f;

			Row.DecisionCount = Flowchart->DecisionCount;
			Row.CorrectDecisionCount = Flowchart->CorrectDecisionCount;
			Row.WrongDecisionCount = Flowchart->WrongDecisionCount;

			Row.DecisionAccuracyPercent =
				Flowchart->DecisionCount > 0
				? 100.f * static_cast<float>(Flowchart->CorrectDecisionCount) /
					static_cast<float>(Flowchart->DecisionCount)
				: 0.f;

			Row.TotalDecisionTimeSec = Flowchart->TotalDecisionTimeSec;
			Row.AverageDecisionTimeSec = Flowchart->AverageDecisionTimeSec;
			Row.MaxDecisionTimeSec = Flowchart->MaxDecisionTimeSec;

			Row.LastFieldChangeText =
				FieldChangeToReadableText(Flowchart->LastFieldChangeType);

			Row.TimeFieldChangeToActionSec =
				Flowchart->FieldChangeTime >= 0.f &&
				Flowchart->FirstOperatorActionAfterFieldChangeTime >= 0.f
				? FMath::Max(0.f, Flowchart->FirstOperatorActionAfterFieldChangeTime - Flowchart->FieldChangeTime)
				: -1.f;

			Row.TimeFieldChangeToFinishSec =
				Flowchart->FieldChangeTime >= 0.f &&
				Flowchart->FlowchartFinishedTime >= 0.f
				? FMath::Max(0.f, Flowchart->FlowchartFinishedTime - Flowchart->FieldChangeTime)
				: -1.f;

			for (const FTrafficFlowchartDecisionMetric& Decision : Flowchart->Decisions)
			{
				if (Decision.DecisionSelectedTime < 0.f ||
					Decision.DecisionTimeSec < 0.f)
				{
					continue;
				}

				FTrafficDashboardDecisionRow DecisionRow;

				DecisionRow.StepIndex = Decision.StepIndex;
				DecisionRow.StepId = Decision.StepId.ToString();
				DecisionRow.StepTitle = StepIdToReadableText(Decision.StepId);
				DecisionRow.DecisionText = Decision.DecisionId.ToString();
				DecisionRow.DecisionTimeSec = Decision.DecisionTimeSec;
				DecisionRow.bWasCorrect = Decision.bWasCorrect;
				DecisionRow.ResultText =
					Decision.bWasCorrect
					? TEXT("Correcta")
					: TEXT("Incorrecta");

				Row.Decisions.Add(DecisionRow);
			}

			Row.Decisions.Sort([](
				const FTrafficDashboardDecisionRow& A,
				const FTrafficDashboardDecisionRow& B)
			{
				return A.StepIndex < B.StepIndex;
			});
		}
		else
		{
			Row.FlowchartStatusText = TEXT("Sin protocolo registrado");
		}

		OutRows.Add(Row);
	}

	OutRows.Sort([](
		const FTrafficDashboardIncidentRow& A,
		const FTrafficDashboardIncidentRow& B)
	{
		return A.ObjectDetectedTime < B.ObjectDetectedTime;
	});
}