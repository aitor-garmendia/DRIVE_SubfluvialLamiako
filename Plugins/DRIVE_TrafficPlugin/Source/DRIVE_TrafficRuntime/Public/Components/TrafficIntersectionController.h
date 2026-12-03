#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficIntersectionController.generated.h"

class ASplineRoad;
class ATrafficCar;

USTRUCT()
struct FIntersectionVehicleState
{
    GENERATED_BODY()

    UPROPERTY()
    TWeakObjectPtr<ATrafficCar> Car;

    UPROPERTY()
    TWeakObjectPtr<ASplineRoad> EntryLane;

    UPROPERTY()
    TWeakObjectPtr<ASplineRoad> ExitLane;

    UPROPERTY()
    float RequestTime = 0.f;

    UPROPERTY()
    float LastSeenTime = 0.f;

    UPROPERTY()
    float ETA = BIG_NUMBER;

    UPROPERTY()
    float DistanceToStopLineCm = BIG_NUMBER;

    UPROPERTY()
    bool bGranted = false;

    UPROPERTY()
    bool bInsideIntersection = false;

    UPROPERTY()
    bool bQueued = false;

    UPROPERTY()
    int32 ArrivalOrder = INDEX_NONE;
};

USTRUCT(BlueprintType)
struct FIntersectionLaneRoute
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    ASplineRoad* EntryLane = nullptr;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    ASplineRoad* ExitLane = nullptr;

    /** Recorrido real por el interior del cruce (mundo, del final de la entrada al inicio de la salida). Vacio = curva
     *  cuadratica entre los dos carriles. Las redes importadas lo traen de SUMO: en nudos alargados o con carriles
     *  desplazados la cuadratica se iba decenas de metros y los coches se salian de la calzada. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    TArray<FVector> PathPoints;

    UPROPERTY(EditAnywhere, BlueprintReadWrite)
    float MinExitFreeSpaceCm = 1600.f;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficIntersectionController : public AActor
{
    GENERATED_BODY()

public:
    ATrafficIntersectionController();

    /** Radio minimo (cm) del recorrido interior entre un acceso y una salida (BIG_NUMBER si es recto o no existe). */
    float GetRouteMinRadiusCm(const ASplineRoad* Entry, const ASplineRoad* Exit);

    virtual void Tick(float DeltaTime) override;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    TArray<ASplineRoad*> EntryLanes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    TArray<ASplineRoad*> ExitLanes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    TArray<FIntersectionLaneRoute> AllowedRoutes;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float ReservationHoldSec = 2.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    bool bOnlyOneCarInsideAtATime = true;

    /** Usar siempre la logica senalizada (prioridad / ceda / stop y, entre iguales, prioridad a la derecha), tambien si
     *  todos los accesos son "sin senalizar": la logica original deja pasar a un coche cada vez, como un stop en todas
     *  las entradas. Lo activan las redes importadas de OSM. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    bool bAlwaysSignedMode = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float StopLineDistanceCm = 350.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float GrantStopLineToleranceCm = 220.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float RequiredStoppedSpeedMs = 0.9f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float GrantTimeoutSec = 4.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float RegrantCooldownSec = 0.35f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    bool bUseRoundRobinBetweenEntries = true;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Queue")
    float QueueSlotSpacingCm = 470.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Queue")
    float QueueTargetToleranceCm = 12.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Queue")
    float QueueBumperGapCm = 140.f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    bool bDebugController = false;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
    float GrantApproachToleranceCm = 850.f;

    // ---- Modo senalizado: via con prioridad / ceda el paso (R-1) / stop (R-2) ----
    // Se activa solo si algun EntryLane tiene ApproachRule distinta de Default. Los coches de la
    // via con prioridad no se detienen; los de ceda/stop entran solo si los vehiculos con
    // prioridad cuyo recorrido se cruza con el suyo llegan despues del hueco critico.

    /** Hueco critico (s) para girar a la derecha desde un acceso que cede. HCM: 6,2 s. Con 5 s, el que arrancaba desde
     *  parado obligaba a frenar por debajo de 30 km/h a uno de cada cuatro coches de la principal. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="1.0"))
    float CriticalGapRightSec = 6.2f;

    /** Hueco critico (s) para cruzar recto desde un acceso que cede. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="1.0"))
    float CriticalGapStraightSec = 6.0f;

    /** Hueco critico (s) para girar a la izquierda (desde un acceso que cede o desde la via con prioridad frente al sentido contrario). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="1.0"))
    float CriticalGapLeftSec = 6.5f;

    /** Hueco critico (s) para girar a la izquierda desde la via con prioridad (cede solo al sentido contrario). HCM: 4,1 s.
     *  Con el de la secundaria (6,5 s) esperaban demasiado en la linea y, como tienen prioridad, taponaban tambien la
     *  secundaria. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="1.0"))
    float CriticalGapMajorLeftSec = 4.1f;

    /** Aceleracion (cm/s2) supuesta para estimar cuando llega al punto de conflicto un coche al que hay que ceder: si va
     *  lento o parado puede arrancar en cualquier momento. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="50"))
    float PriorityArrivalAccelCmps2 = 250.f;

    /** Salida libre: al primer coche del carril de salida se le suma lo que recorre en este tiempo (lo que tarda el que
     *  entra en arrancar y llegar a la salida). Uno que se aleja a 50 km/h ya no la ocupa; uno parado (cola que llega al
     *  cruce) si. Antes se exigian los 16 m aunque se fuera alejando y el hueco efectivo crecia 1-2 s tras cada coche. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection", meta=(ClampMin="0"))
    float ExitClearLookaheadSec = 1.5f;

    /** Salida libre si el primer coche del carril de salida esta en marcha (> 2 m/s) y deja al menos este hueco (cm): lo
     *  sigo con el IDM. Los metros de la ruta (MinExitFreeSpaceCm) solo se exigen si esta parado o casi (cola que llega
     *  al cruce). Antes el de la principal que llevaba delante a uno de la secundaria acelerando perdia el paso y
     *  frenaba para la linea, y el siguiente de la secundaria esperaba de mas. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection", meta=(ClampMin="0"))
    float ExitMovingLeaderMinSpaceCm = 800.f;

    /** Coche ya dentro del cruce con recorrido incompatible: deja de bloquear si habra rebasado la zona de conflicto
     *  con este margen (s) antes de que yo llegue a ella (como el conductor que arranca en cuanto le pasa por delante). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="0"))
    float InsideClearMarginSec = 1.0f;

    /** Distancia (cm) a la linea a partir de la cual un coche que cede puede recibir paso sin detenerse (R-1). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="0"))
    float YieldGrantDistanceCm = 2500.f;

    /** Velocidad maxima (m/s) a la que un coche que cede (R-1) puede recibir paso sin detenerse. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="0"))
    float YieldMaxGrantSpeedMs = 5.0f;

    /** Velocidad maxima (m/s) para que un coche ante un stop (R-2) se considere detenido. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="0"))
    float StopRequiredSpeedMs = 0.5f;

    /** Dos recorridos se cruzan si en algun punto se acercan menos que esto (cm). */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Priority", meta=(ClampMin="50"))
    float RouteConflictDistanceCm = 220.f;

    /** Accesos sin pesos propios (ASplineRoad::NextRoadWeights) que pueden seguir recto: proporcion que sigue recto;
     *  el resto se reparte entre los giros. A partes iguales, la mitad de la via principal giraba hacia la secundaria. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection|Routing", meta=(ClampMin="0", ClampMax="1"))
    float StraightShare = 0.8f;

    bool IsSignedPriorityMode() const;
    /** Cruce en el que solo se juntan carriles en uno: no se cruza nada. El principal sigue y los demas se incorporan con ceda;
     *  como cruce, el que cedia se paraba justo donde se juntan y le cortaba el paso al principal (Eje33). */
    void ConvertIfConvergence();

    void RegisterApproachingVehicle(ATrafficCar* Car, ASplineRoad* Entry, ASplineRoad* Exit);
    void NotifyVehicleEntered(ATrafficCar* Car);
    void NotifyVehicleExited(ATrafficCar* Car);

    bool HasEnterPermission(const ATrafficCar* Car) const;

    /** Diagnostico del modo senalizado: por que no tiene paso el primero de un acceso (vacio si lo tiene o no es el primero). */
    FString GetSignedBlockReason(const ATrafficCar* Car) const;
    bool ShouldVehicleStop(const ATrafficCar* Car) const;
    bool IsHeadVehicle(const ATrafficCar* Car) const;
    bool IsVehicleQueued(const ATrafficCar* Car) const;

    int32 GetQueueIndexForVehicle(const ATrafficCar* Car) const;
    bool GetDistanceToQueueTargetCm(const ATrafficCar* Car, float& OutDistanceCm) const;

protected:
    virtual void BeginPlay() override;

private:
    UPROPERTY()
    TArray<FIntersectionVehicleState> WaitingVehicles;

    // Modo senalizado
    struct FRouteGeom
    {
        TWeakObjectPtr<ASplineRoad> Entry;
        TWeakObjectPtr<ASplineRoad> Exit;
        TArray<FVector> Points;
        float MinRadiusCm = BIG_NUMBER;
    };
    TArray<FRouteGeom> RouteGeoms;
    TSet<TWeakObjectPtr<const ATrafficCar>> SignedGranted;
    TMap<TWeakObjectPtr<const ATrafficCar>, FString> SignedBlockReason;
    /** Cuando se concedio el paso a cada coche que lo tiene (para no retirarselo mientras arranca). */
    TMap<TWeakObjectPtr<const ATrafficCar>, float> SignedGrantTime;
    int8 SignedModeCache = -1;

    void EvaluateSigned();
    const FRouteGeom* GetRouteGeom(const ASplineRoad* Entry, const ASplineRoad* Exit);
public:
    /** Recorrido explicito de la ruta (PathPoints de AllowedRoutes), si lo tiene. */
    bool GetRoutePath(const ASplineRoad* Entry, const ASplineRoad* Exit, TArray<FVector>& OutPoints) const;
private:
    bool RoutesConflict(const ASplineRoad* EntryA, const ASplineRoad* ExitA, const ASplineRoad* EntryB, const ASplineRoad* ExitB);
    /** Si los recorridos A y B se cruzan: longitudes (cm) a lo largo de B hasta el inicio y el final de la zona de conflicto. */
    bool GetConflictZoneOnB(const ASplineRoad* EntryA, const ASplineRoad* ExitA, const ASplineRoad* EntryB, const ASplineRoad* ExitB, float& OutArcStartB, float& OutArcEndB);
    /** Longitud recorrida (cm) a lo largo del recorrido interior Entry->Exit hasta el punto mas cercano a Pos. */
    float GetProgressAlongRoute(const ASplineRoad* Entry, const ASplineRoad* Exit, const FVector& Pos);
    static int32 RuleRank(const ASplineRoad* Entry);
    float CriticalGapFor(const ASplineRoad* Entry, const ASplineRoad* Exit) const;

    UPROPERTY()
    TArray<TWeakObjectPtr<ATrafficCar>> VehiclesInside;

    UPROPERTY()
    TWeakObjectPtr<ATrafficCar> GrantedCar;

    UPROPERTY()
    TWeakObjectPtr<ASplineRoad> GrantedEntryLane;

    UPROPERTY()
    TWeakObjectPtr<ASplineRoad> GrantedExitLane;

    UPROPERTY()
    float GrantStartTime = -BIG_NUMBER;

    UPROPERTY()
    int32 LastGrantedEntryIndex = INDEX_NONE;

    UPROPERTY()
    float LastGrantReleasedTime = -BIG_NUMBER;

    UPROPERTY()
    int32 NextArrivalOrder = 0;

    void Evaluate();
    void CleanupInvalidStates();
    void ClearGrant();

    ATrafficCar* GetHeadVehicleForEntry(ASplineRoad* Entry) const;
    float GetDistanceToEnd(const ATrafficCar* Car, const ASplineRoad* Lane) const;

    bool IsRouteAllowed(ASplineRoad* Entry, ASplineRoad* Exit) const;
    bool IsExitFree(ASplineRoad* Exit, float MinSpace) const;
    bool IsGrantedCarStillValid() const;
    bool IsGrantedCarStillHeadOfEntry() const;
    bool HasGrantedCarTimedOut() const;
    int32 FindEntryIndex(const ASplineRoad* Entry) const;
    bool IsCarCloseEnoughToStopLine(const FIntersectionVehicleState& State) const;
    FIntersectionVehicleState* ChooseNextVehicleToGrant();

    FIntersectionVehicleState* FindState(ATrafficCar* Car);
    const FIntersectionVehicleState* FindStateConst(const ATrafficCar* Car) const;
    const FIntersectionLaneRoute* FindRoute(const ASplineRoad* Entry, const ASplineRoad* Exit) const;

    void BuildOrderedQueueForEntry(const ASplineRoad* Entry, TArray<const FIntersectionVehicleState*>& OutStates) const;

    bool IsStateEligible(const FIntersectionVehicleState& State) const;
    bool HasPriorityByTrafficRules(const FIntersectionVehicleState& A, const FIntersectionVehicleState& B) const;
    bool ShouldAWinOverB(const FIntersectionVehicleState& A, const FIntersectionVehicleState& B) const;
};