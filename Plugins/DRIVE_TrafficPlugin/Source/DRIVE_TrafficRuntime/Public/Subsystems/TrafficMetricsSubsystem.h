#pragma once

#include "CoreMinimal.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "TrafficMetricsSubsystem.generated.h"

class ATrafficCar;
class ASplineRoad;
class AActor;

UENUM(BlueprintType)
enum class ETrafficMetricVehicleType : uint8
{
	Car		UMETA(DisplayName="Turismo"),
	Van		UMETA(DisplayName="Furgoneta"),
	Truck	UMETA(DisplayName="Camion"),
	Unknown UMETA(DisplayName="Unknown")
};

UENUM(BlueprintType)
enum class ETrafficSafetyEventType : uint8
{
	MinDistance				UMETA(DisplayName="Min Distance"),
	LowTTC					UMETA(DisplayName="Low TTC"),
	EmergencyBrake			UMETA(DisplayName="Emergency Brake"),
	Overlap					UMETA(DisplayName="Overlap / Collision"),
	DangerousLaneChange		UMETA(DisplayName="Dangerous Lane Change"),
	TooSmallLaneChangeGap	UMETA(DisplayName="Too Small Lane Change Gap"),
	Overspeed				UMETA(DisplayName="Overspeed")
};

USTRUCT(BlueprintType)
struct FTrafficGlobalMetrics
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 VehiclesSpawned = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 VehiclesDespawned = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float TotalDistanceCm = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float TotalStoppedTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 TotalStops = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedSpeedKmh = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpeedSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedTravelTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 TravelTimeSamples = 0;

	// ================= SPAWN METRICS =================

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float LastSpawnTimeSec = -1.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedTimeBetweenSpawnsSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpawnIntervalSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpawnedCars = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpawnedVans = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpawnedTrucks = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpawnedUnknown = 0;

    // Safety Metrics

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    float GlobalMinVehicleDistanceCm = BIG_NUMBER;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    float GlobalMinTTCSeconds = BIG_NUMBER;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    int32 EmergencyBrakeEvents = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    int32 OverlapOrCollisionEvents = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    int32 DangerousLaneChangeEvents = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    int32 TooSmallLaneChangeGapEvents = 0;

    UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
    int32 OverspeedEvents = 0;
};

USTRUCT(BlueprintType)
struct FTrafficVehicleMetrics
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 VehicleId = -1;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString VehicleName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	ETrafficMetricVehicleType VehicleType =
		ETrafficMetricVehicleType::Unknown;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float SpawnTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float DespawnTimeSec = -1.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float DistanceTravelledCm = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedSpeedKmh = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpeedSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float MaxSpeedKmh = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float StoppedTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 StopCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 HardBrakeCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 LaneChangeSuccessCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 LaneChangeFailCount = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float TimeBehindVehicleSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float MinLeaderGapCm = BIG_NUMBER;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	bool bCurrentlyStopped = false;
};

USTRUCT(BlueprintType)
struct FTrafficLaneMetrics
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString LaneName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedVehicleCount = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 VehicleCountSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedSpeedKmh = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 SpeedSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedDensityVehPerKm = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 DensitySamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedOccupancy = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 OccupancySamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 MaxQueueLength = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 LaneChangesIn = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 LaneChangesOut = 0;
};

USTRUCT(BlueprintType)
struct FTrafficObstacleMetrics
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString ObstacleName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString LaneName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float RegisteredTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float UnregisteredTimeSec = -1.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float ObstacleS = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	bool bActive = true;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 AffectedVehicles = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedReactionTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 ReactionSamples = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float AccumulatedWaitingTimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 LaneChangesByObstacle = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 FailedAvoidanceVehicles = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 MaxQueueLength = 0;
};

USTRUCT(BlueprintType)
struct FTrafficSafetyEvent
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float TimeSec = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int64 FixedStep = 0;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	ETrafficSafetyEventType EventType =
		ETrafficSafetyEventType::MinDistance;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	int32 VehicleId = -1;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString VehicleName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString OtherVehicleName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString LaneName;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	float Value = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	FString Details;
};

USTRUCT()
struct FTrafficObstacleFailedCars
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<TWeakObjectPtr<ATrafficCar>> Cars;
};

UENUM(BlueprintType)
enum class ETrafficIncidentType : uint8
{
	Unknown        UMETA(DisplayName="Desconocida"),
	RoadObject     UMETA(DisplayName="Objeto en via"),
	Accident       UMETA(DisplayName="Accidente"),
	BrokenVehicle  UMETA(DisplayName="Vehiculo averiado"),
	LaneClosure    UMETA(DisplayName="Carril cerrado"),
	Fire           UMETA(DisplayName="Incendio")
};

UENUM(BlueprintType)
enum class ETrafficIncidentAffectedLaneScope : uint8
{
	Unknown UMETA(DisplayName="Desconocido"),
	Left    UMETA(DisplayName="Carril izquierdo"),
	Right   UMETA(DisplayName="Carril derecho"),
	Both    UMETA(DisplayName="Ambos carriles")
};

USTRUCT(BlueprintType)
struct FTrafficIncidentBaseMetrics
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	FString IncidentId;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	ETrafficIncidentType IncidentType = ETrafficIncidentType::Unknown;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	FString SourceActorName;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	FVector SourceWorldLocation = FVector::ZeroVector;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	FString AffectedLaneName;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	FString AffectedLaneSide;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	ETrafficIncidentAffectedLaneScope AffectedLaneScope = ETrafficIncidentAffectedLaneScope::Unknown;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float AffectedLaneS = -1.f;

	// Momento en el que aparece físicamente la incidencia/objeto.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float IncidentStartTime = -1.f;

	// Momento en el que el SCADA/sistema detecta la incidencia.
	// De momento lo pondremos igual que IncidentStartTime.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float ObjectDetectedTime = -1.f;

	// Momento en el que deja de haber objeto/incidencia física en la vía.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float ObjectClearedTime = -1.f;

	// Densidad configurada en el momento de detección.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float TrafficDensityPercentAtDetection = 0.f;

	// Número de coches activos cuando se detecta la incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int32 ActiveVehiclesAtDetection = 0;

	// Vehículos que han llegado a estar afectados por esta incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	TArray<FString> AffectedVehicleNames;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int32 VehiclesAffectedCount = 0;

	// Paso fijo exacto en el que aparece físicamente la incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int64 IncidentStartFixedStep = -1;

	// Paso fijo exacto en el que SCADA detecta/muestra la incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int64 ObjectDetectedFixedStep = -1;

	// Paso fijo exacto en el que se retira físicamente la incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int64 ObjectClearedFixedStep = -1;

	// Densidad real de toda la red en el momento de detección, en veh/km.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float NetworkDensityVehPerKmAtDetection = 0.f;

	// Densidad real del carril afectado en el momento de detección, en veh/km.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float AffectedLaneDensityVehPerKmAtDetection = 0.f;

	// Número de vehículos presentes en el carril afectado en el momento de detección.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	int32 AffectedLaneVehiclesAtDetection = 0;

	// Longitud total considerada para el carril afectado, en km.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Incident")
	float AffectedLaneLengthKmAtDetection = 0.f;
};

USTRUCT(BlueprintType)
struct FTrafficFlowchartDecisionMetric
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FString IncidentId;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FName StepId = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	int32 StepIndex = -1;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float StepShownTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float DecisionSelectedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float DecisionTimeSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FName DecisionId = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	bool bWasCorrect = false;
};

USTRUCT(BlueprintType)
struct FTrafficFlowchartMetrics
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FString IncidentId;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FName FlowchartName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float FlowchartActivatedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float FlowchartFinishedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	bool bFlowchartFinished = false;

	// Cambio en campo: objeto retirado, carril liberado, tráfico reanudado, etc.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FName LastFieldChangeType = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float FieldChangeTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float FirstOperatorActionAfterFieldChangeTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	FName FirstOperatorActionAfterFieldChangeName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	int32 DecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	int32 CorrectDecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	int32 WrongDecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float TotalDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float AverageDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	float MaxDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Flowchart")
	TArray<FTrafficFlowchartDecisionMetric> Decisions;
};

USTRUCT(BlueprintType)
struct FTrafficInitialReactionMetrics
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FString IncidentId;

	// Momento base desde el que calculamos todo.
	// Normalmente será ObjectDetectedTime de la incidencia.
	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float IncidentDetectedTime = -1.f;

	// ================= PRIMERA INTERACCIÓN =================

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float FirstInteractionTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FName FirstInteractionName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float TimeToFirstInteractionSec = -1.f;

	// ================= PANEL CORRECTO =================

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float CorrectPanelOpenedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FName CorrectPanelName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float TimeToCorrectPanelSec = -1.f;

	// ================= SELECCIÓN DE INCIDENCIA =================

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float IncidentSelectedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FName SelectedIncidentName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	bool bIncidentSelectionCorrect = false;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float TimeToIncidentSelectionSec = -1.f;

	// ================= PRIMERA ACCIÓN =================

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float FirstActionTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FName FirstActionName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	bool bFirstActionWasValid = false;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float TimeToFirstActionSec = -1.f;

	// ================= PRIMERA ACCIÓN VÁLIDA =================

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float FirstValidActionTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	FName FirstValidActionName = NAME_None;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|InitialReaction")
	float TimeToFirstValidActionSec = -1.f;
};

USTRUCT(BlueprintType)
struct FTrafficDashboardDecisionRow
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 StepIndex = -1;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString StepId;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString StepTitle;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString DecisionText;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float DecisionTimeSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	bool bWasCorrect = false;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString ResultText;
};

USTRUCT(BlueprintType)
struct FTrafficDashboardIncidentRow
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString IncidentId;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString IncidentTypeText;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString AffectedLaneText;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float IncidentStartTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float ObjectDetectedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float ObjectClearedTime = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float DetectionDelaySec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float IncidentDurationSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float ConfiguredTrafficDensityPercent = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float NetworkDensityVehPerKm = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 ActiveVehiclesAtDetection = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 VehiclesAffectedCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString FlowchartName;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	bool bFlowchartFinished = false;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString FlowchartStatusText;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float TimeObjectToFlowchartSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float TotalFlowchartTimeSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 DecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 CorrectDecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	int32 WrongDecisionCount = 0;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float DecisionAccuracyPercent = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float TotalDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float AverageDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float MaxDecisionTimeSec = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	FString LastFieldChangeText;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float TimeFieldChangeToActionSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	float TimeFieldChangeToFinishSec = -1.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Metrics|Dashboard")
	TArray<FTrafficDashboardDecisionRow> Decisions;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficMetricsSubsystem: public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

	// ================= TIEMPO =================

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Time")
	float GetSimTimeSeconds() const;

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Time")
	float GetSimDeltaSeconds() const;

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Time")
	int64 GetSimFixedStep() const;

	// ================= CONTROL =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics")
	void ResetMetrics();

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics")
	const FTrafficGlobalMetrics& GetGlobalMetrics() const
	{
		return GlobalMetrics;
	}

	// ================= EVENTOS =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	int32 NotifyVehicleSpawned(ATrafficCar* Car);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	void NotifyVehicleDespawned(ATrafficCar* Car);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	void NotifyVehicleSpeedSample(ATrafficCar* Car, float SpeedKmh, float DeltaTime);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	void NotifyVehicleDistanceSample(ATrafficCar* Car, float DistanceDeltaCm);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	void NotifyVehicleStoppedSample(ATrafficCar* Car, float DeltaTime);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
	void NotifyVehicleHardBrake(ATrafficCar* Car);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|LaneChange")
	void NotifyLaneChangeSuccess(ATrafficCar* Car, ASplineRoad* FromLane, ASplineRoad* ToLane);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|LaneChange")
	void NotifyLaneChangeFailed(ATrafficCar* Car, ASplineRoad* FromLane, ASplineRoad* TargetLane);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Vehicles")
    void NotifyVehicleMovingSample(ATrafficCar* Car);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Lanes")
    void SampleLaneMetrics();

    void NotifyVehicleBehindLeaderSample(ATrafficCar* Car, float GapCm, float DeltaTime);

    const TMap<TWeakObjectPtr<ASplineRoad>, FTrafficLaneMetrics>& GetLaneMetrics() const
    {
        return LaneMetricsByLane;
    }

    UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Spawn")
    float GetAverageSpawnIntervalSec() const
    {
        return GlobalMetrics.SpawnIntervalSamples > 0 ? GlobalMetrics.AccumulatedTimeBetweenSpawnsSec / static_cast<float>(GlobalMetrics.SpawnIntervalSamples): 0.f;
    }

    // Obstacles
    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyObstacleRegistered(AActor* ObstacleActor, ASplineRoad* Lane, float ObstacleS);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyObstacleUnregistered(AActor* ObstacleActor);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyVehicleAffectedByObstacle(ATrafficCar* Car, AActor* ObstacleActor, float DistanceToObstacleCm);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyVehicleWaitingBehindObstacle(ATrafficCar* Car, AActor* ObstacleActor, float DeltaTime);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyObstacleLaneChange(ATrafficCar* Car, AActor* ObstacleActor);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyObstacleAvoidanceFailed(ATrafficCar* Car, AActor* ObstacleActor);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Obstacles")
    void NotifyObstacleQueueLength(AActor* ObstacleActor, int32 QueueLength);

    UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Safety")
    const TArray<FTrafficSafetyEvent>& GetSafetyEvents() const
    {
        return SafetyEvents;
    }

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Safety")
    void NotifySafetyEvent(ATrafficCar* Car, ETrafficSafetyEventType EventType, float Value, const FString& Details, ATrafficCar* OtherCar = nullptr, ASplineRoad* Lane = nullptr);

    UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Export")
    void ExportMetricsToCSV();

	// ================= INCIDENTES BASE =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	FString StartIncident(AActor* SourceActor, ETrafficIncidentType IncidentType, ASplineRoad* AffectedLane, float AffectedLaneS, bool bDetectedImmediately = false);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void MarkObjectDetected(AActor* SourceActor);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void MarkObjectCleared(AActor* SourceActor);

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Incident")
	bool GetIncidentById(const FString& IncidentId, FTrafficIncidentBaseMetrics& OutIncident) const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void GetAllBaseIncidents(TArray<FTrafficIncidentBaseMetrics>& OutIncidents) const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident|Debug")
	void DumpIncidentBaseMetricsToLog() const;

	// ================= FLUJOGRAMA / PROTOCOLO =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartActivated(AActor* SourceActor, FName FlowchartName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartStepShown(AActor* SourceActor, FName StepId);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartDecisionSelected(AActor* SourceActor, FName StepId, FName DecisionId, bool bWasCorrect);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFieldChanged(AActor* SourceActor, FName FieldChangeType);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyOperatorAction(AActor* SourceActor, FName ActionName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartFinished(AActor* SourceActor, FName FlowchartName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void GetAllFlowchartMetrics(TArray<FTrafficFlowchartMetrics>& OutMetrics) const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart|Debug")
	void DumpFlowchartMetricsToLog() const;

	// ================= FLUJOGRAMA / PROTOCOLO - LATEST INCIDENT =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartActivatedLatest(FName FlowchartName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartStepShownLatest(FName StepId);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartDecisionSelectedLatest(FName StepId, FName DecisionId, bool bWasCorrect);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyOperatorActionLatest(FName ActionName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFlowchartFinishedLatest(FName FlowchartName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Flowchart")
	void NotifyFieldChangedLatest(FName FieldChangeType);

	// ================= REACCIÓN INICIAL =================

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void NotifyInitialInteractionLatest(FName InteractionName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void NotifyCorrectPanelOpenedLatest(FName PanelName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void NotifyIncidentSelectedLatest(FName SelectedIncidentName, bool bIsCorrectSelection);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void NotifyInitialActionLatest(FName ActionName, bool bIsValidAction);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void NotifyInitialActionAutoLatest(FName ActionName);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction")
	void GetAllInitialReactionMetrics(TArray<FTrafficInitialReactionMetrics>& OutMetrics) const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|InitialReaction|Debug")
	void DumpInitialReactionMetricsToLog() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void SetIncidentAffectedLaneScopeLatest(ETrafficIncidentAffectedLaneScope NewScope);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void NotifyVehicleAffectedByIncident(ATrafficCar* Car, AActor* SourceActor, float DistanceToIncidentCm);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	FString StartAccidentIncident(AActor* AccidentSourceActor, const TArray<ATrafficCar*>& AccidentCars, ASplineRoad* AffectedLane, float AffectedLaneS);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Incident")
	void LinkBlockingActorToIncident(AActor* IncidentSourceActor, AActor* BlockingActor);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|SCADA")
	void RegisterScadaIncidentSource(const FString& ScadaCode, AActor* SourceActor);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|SCADA")
	bool NotifyScadaIncidentDetectedByCode(const FString& ScadaCode);

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|SCADA")
	bool NotifyActiveScadaIncidentCleared();

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|SCADA")
	AActor* GetScadaIncidentSourceForCode(const FString& ScadaCode) const;


	// ---------- Metricas para mostrar ----------

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Dashboard")
	void GetDashboardIncidentRows(TArray<FTrafficDashboardIncidentRow>& OutRows) const;

	UFUNCTION(BlueprintPure, Category="Traffic|Metrics|Export")
	FString GetMetricsOutputDirectory() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Metrics|Export")
	bool OpenMetricsOutputDirectory();

	// ---------------------------------------------

private:

	UPROPERTY()
	FTrafficGlobalMetrics GlobalMetrics;

	UPROPERTY()
	TMap<TWeakObjectPtr<ATrafficCar>, FTrafficVehicleMetrics> VehicleMetricsByCar;

	UPROPERTY()
	int32 NextVehicleId = 1;

	ETrafficMetricVehicleType ConvertVehicleType(const ATrafficCar* Car) const;
	FTrafficVehicleMetrics* FindVehicleMetrics(ATrafficCar* Car);
	FTrafficVehicleMetrics& FindOrCreateVehicleMetrics(ATrafficCar* Car);

    UPROPERTY()
    TMap<TWeakObjectPtr<ASplineRoad>, FTrafficLaneMetrics> LaneMetricsByLane;

    FTimerHandle LaneMetricsTimerHandle;
    void StartLaneMetricsSampling();

    //Obstacles
    UPROPERTY()
    TMap<TWeakObjectPtr<AActor>, FTrafficObstacleMetrics> ObstacleMetricsByActor;

    UPROPERTY()
    TMap<TWeakObjectPtr<AActor>, FTrafficObstacleFailedCars> FailedCarsByObstacle;

    UPROPERTY()
    TMap<TWeakObjectPtr<ATrafficCar>, TWeakObjectPtr<AActor>> ActiveObstacleByCar;

    UPROPERTY()
    TMap<TWeakObjectPtr<ATrafficCar>, float> FirstObstacleSeenTimeByCar;

    UPROPERTY()
    TArray<FTrafficSafetyEvent> SafetyEvents;

	FString BuildSimulationSummaryCSV() const;
	FString BuildVehicleMetricsCSV() const;
	FString BuildLaneMetricsCSV() const;
	FString BuildObstacleMetricsCSV() const;
	FString BuildSafetyEventsCSV() const;
	FString BuildIncidentBaseMetricsCSV() const;
	FString BuildFlowchartSummaryMetricsCSV() const;
	FString BuildFlowchartDecisionMetricsCSV() const;
	FString BuildInitialReactionMetricsCSV() const;

	bool SaveCSVFile(const FString& FileName, const FString& Content) const;


	UPROPERTY()
	TMap<FString, FTrafficIncidentBaseMetrics> BaseIncidentsById;

	UPROPERTY()
	TMap<TWeakObjectPtr<AActor>, FString> IncidentIdBySourceActor;

	UPROPERTY()
	TMap<FString, TWeakObjectPtr<ASplineRoad>> IncidentLaneById;

	UPROPERTY()
	TMap<TWeakObjectPtr<AActor>, FString> IncidentIdByBlockingActor;

	UPROPERTY()
	int32 NextIncidentNumericId = 1;

	// ================= FLUJOGRAMA / PROTOCOLO =================

	UPROPERTY()
	TMap<FString, FTrafficFlowchartMetrics> FlowchartMetricsByIncidentId;

	UPROPERTY()
	FString ActiveFlowchartIncidentId;

	// ================= REACCIÓN INICIAL =================

	UPROPERTY()
	TMap<FString, FTrafficInitialReactionMetrics> InitialReactionMetricsByIncidentId;

	FString ResolveLatestIncidentIdForInitialReaction() const;
	FTrafficInitialReactionMetrics& FindOrCreateInitialReactionMetrics(const FString& IncidentId);
	void RefreshInitialReactionDerivedTimes(FTrafficInitialReactionMetrics& Metrics) const;

	float ComputeNetworkDensityVehPerKm(int32& OutVehicleCount, float& OutTotalLengthKm) const;
	float ComputeDensityVehPerKmForLanes(const TArray<ASplineRoad*>& Lanes, int32& OutVehicleCount, float& OutTotalLengthKm) const;
	void BuildAffectedLaneSetForIncident(const FTrafficIncidentBaseMetrics& Incident, TArray<ASplineRoad*>& OutLanes) const;
	void FillIncidentDetectionSnapshot(FTrafficIncidentBaseMetrics& Incident);
	
	FString GenerateIncidentId();
	FTrafficIncidentBaseMetrics* FindIncidentBySourceActor(AActor* SourceActor);
	int32 CountActiveTrafficVehicles() const;

	float ComputeTrafficDensityPercent() const;
	FString LaneSideToString(const ASplineRoad* Lane) const;
	FString IncidentTypeToString(ETrafficIncidentType IncidentType) const;

	ETrafficIncidentAffectedLaneScope LaneToAffectedLaneScope(const ASplineRoad* Lane) const;
	FString AffectedLaneScopeToString(ETrafficIncidentAffectedLaneScope Scope) const;
	bool IsInitialActionValidForIncident(FName ActionName, const FTrafficIncidentBaseMetrics& Incident) const;

	FString ResolveIncidentIdFromSourceActor(AActor* SourceActor) const;
	FTrafficFlowchartMetrics* FindFlowchartMetricsBySourceActor(AActor* SourceActor);
	FTrafficFlowchartMetrics& FindOrCreateFlowchartMetrics(const FString& IncidentId);

	void RecalculateFlowchartDecisionStats(FTrafficFlowchartMetrics& FlowchartMetrics) const;

	FString ResolveLatestIncidentIdForFlowchart() const;
	FTrafficIncidentBaseMetrics* FindIncidentByAnyActor(AActor* Actor);

	FString NormalizeScadaCode(const FString& InCode) const;
	TMap<FString, TWeakObjectPtr<AActor>> ScadaIncidentSourceByCode;
	TWeakObjectPtr<AActor> ActiveScadaIncidentSourceActor;
	FString ActiveScadaIncidentCode;
};