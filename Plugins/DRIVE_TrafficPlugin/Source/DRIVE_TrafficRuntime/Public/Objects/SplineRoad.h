#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Components/SplineComponent.h"
#include "Components/VehicleListComponent.h"
#include "SplineRoad.generated.h"

class ASplineRoad;
class ATrafficIntersectionController;
class ATrafficRoundaboutController;

UENUM(BlueprintType)
enum class ETrafficLaneSide : uint8
{
	RightMost	UMETA(DisplayName="Right Most / Carril Derecho"),
	Middle		UMETA(DisplayName="Middle / Carril Central"),
	LeftMost	UMETA(DisplayName="Left Most / Carril Izquierdo")
};

/** Regla de paso de un carril de entrada a un cruce gestionado (Reglamento General de Circulacion, 8.1-IC). */
UENUM(BlueprintType)
enum class ETrafficApproachRule : uint8
{
	Default		UMETA(DisplayName="Sin senalizar (prioridad a la derecha)"),
	Priority	UMETA(DisplayName="Via con prioridad"),
	Yield		UMETA(DisplayName="Ceda el paso (R-1)"),
	Stop		UMETA(DisplayName="Stop (R-2)")
};

USTRUCT(BlueprintType)
struct FSplineLink
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic")
	ASplineRoad* To = nullptr;
};

USTRUCT(BlueprintType)
struct FTrafficSpeedLimitPoint
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
    float DistanceCm = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
    float SpeedLimitKmh = 80.f;
};

USTRUCT(BlueprintType)
struct FTrafficLaneClosurePoint
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Closure")
    float DistanceCm = 0.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Closure")
    bool bLaneOpen = true;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ASplineRoad : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	ASplineRoad();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	ASplineRoad* LeftParallel = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	ASplineRoad* RightParallel = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	TArray<ASplineRoad*> NextRoads;

	/** Proporcion de coches hacia cada carril de NextRoads (mismo orden; se normaliza), como los conteos de giros de
	 *  la microsimulacion. Vacio = automatico: en un acceso de cruce, StraightShare del controlador sigue recto y el
	 *  resto se reparte entre los giros; en lo demas, a partes iguales. Solo si el coche elige al azar
	 *  (bRandomizeNextRoad). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	TArray<float> NextRoadWeights;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	ETrafficLaneSide LaneSide = ETrafficLaneSide::RightMost;

	// Intersections 
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bIsIntersectionApproach = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionDecisionStartCm = 1800.f;

	/** Regla de paso de este carril si es entrada a un cruce. Si algun carril de entrada del
	 *  controlador no es Default, el cruce funciona en modo senalizado (prioridad / ceda / stop). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	ETrafficApproachRule ApproachRule = ETrafficApproachRule::Default;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionConflictZoneCm = 450.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bDebugIntersection = false;

	UPROPERTY(VisibleAnywhere, Category="Traffic|Debug")
	bool bRegisteredInNetwork = false;

	// Carriles 2-1
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	bool bIsForcedMergeLane = false;

	/** Fin abierto: el trafico sale de la red al final de este carril sin frenar (borde de una red importada). Sin
	 *  esto el coche paraba al final y desaparecia a los 2 s: un coche cada 3-4 s y cola en las salidas. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	bool bOpenEnd = false;

	/** Sin fisica: los coches de trafico van siempre en modo simple (sin fisica) por este carril y al acercarse a el.
	 *  Para tramos donde el firme del diseno tiene escalones en los que los coches con fisica se enganchan o vuelcan:
	 *  en modo simple siguen el carril y la altura del suelo y pasan el escalon como un resalto. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Graph")
	bool bNoPhysicsTraffic = false;

	/** Tramos del carril dentro de un tunel: pares (S inicio, S fin) en cm. Los rellena ATrafficTunnelZone al empezar
	 *  la partida (o un importador de red). Los usan los faros (obligatorios en tuneles) sin consultas fisicas. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Tunnel")
	TArray<FVector2D> TunnelRangesS;

	/** Algun tramo de tunel se solapa con [S0, S1] (cm). */
	bool IsTunnelBetween(float S0, float S1) const;

	/** Anade un tramo de tunel, fusionandolo con los que se solapen. */
	void AddTunnelRange(float S0, float S1);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	ASplineRoad* MergeTargetLane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergeDecisionStartCm = 3500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergePointCm = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergeReservationLengthCm = 900.f;

	// Intersections
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	ATrafficIntersectionController* IntersectionController = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float StopLineOffsetCm = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float EntryCommitDistanceCm = 80.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bBlockLaneChangeNearIntersection = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float LaneChangeBlockDistanceCm = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bIsIntersectionExit = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	bool bIsRoundaboutApproach = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	bool bIsRoundaboutRing = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	bool bIsRoundaboutExit = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	ATrafficRoundaboutController* RoundaboutController = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutDecisionStartCm = 2200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutStopLineDistanceCm = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEntryCommitDistanceCm = 100.f;

	// Velocidad máxima permitida en este carril
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed", meta=(ClampMin="0.0"))
	float LaneSpeedLimitKmh = 50.f;

	// Si false, el carril no limita la velocidad y se usa la del coche
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	bool bOverrideSpeedLimit = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|Segments")
	bool bUseSpeedLimitPoints = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|Segments")
	TArray<FTrafficSpeedLimitPoint> SpeedLimitPoints;

	UFUNCTION(BlueprintCallable, Category="Traffic|Speed")
	void SetLaneSpeedLimitKmh(float NewSpeedLimitKmh);

	UFUNCTION(BlueprintCallable, Category="Traffic|Speed")
	void RegisterSpeedLimitPoint(float DistanceCm, float NewSpeedLimitKmh);

	UFUNCTION(BlueprintPure, Category="Traffic|Speed")
	float GetSpeedLimitAtDistance(float DistanceCm) const;

	UFUNCTION(BlueprintPure, Category="Traffic|Speed")
	bool GetUpcomingLowerSpeedLimit(float CurrentS, float LookAheadCm, float& OutDistanceToChangeCm, float& OutNewSpeedLimitKmh) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Closure")
	bool bUseLaneClosurePoints = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Closure")
	TArray<FTrafficLaneClosurePoint> LaneClosurePoints;

	UFUNCTION(BlueprintCallable, Category="Traffic|Closure")
	void RegisterLaneClosurePoint(float DistanceCm, bool bLaneOpen);

	UFUNCTION(BlueprintPure, Category="Traffic|Closure")
	bool IsLaneOpenAtDistance(float DistanceCm) const;

	UFUNCTION(BlueprintPure, Category="Traffic|Closure")
	bool GetNearestClosureAhead(float CurrentS, float LookAheadCm, float& OutDistanceToClosureCm, float& OutClosureS) const;

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;

public:	
	// Called every frame
	virtual void Tick(float DeltaTime) override;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly)
	USplineComponent* Spline;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic")
	UVehicleListComponent* VehicleList = nullptr;
};
