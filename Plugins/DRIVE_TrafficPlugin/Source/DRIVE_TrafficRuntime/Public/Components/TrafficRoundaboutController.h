#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficRoundaboutController.generated.h"

class ASplineRoad;
class ATrafficCar;

USTRUCT(BlueprintType)
struct FRoundaboutEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	ASplineRoad* ApproachLane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float EntrySOnRing = 0.f;
};

USTRUCT(BlueprintType)
struct FRoundaboutExit
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	ASplineRoad* ExitLane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float ExitSOnRing = 0.f;

	/** Peso relativo de esta salida al elegir destino (el generador lo pone segun los carriles del ramal). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float Weight = 1.f;
};

USTRUCT()
struct FRoundaboutRequest
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<ATrafficCar> Car;

	UPROPERTY()
	TWeakObjectPtr<ASplineRoad> ApproachLane;

	UPROPERTY()
	TWeakObjectPtr<ASplineRoad> DesiredExitLane;

	UPROPERTY()
	float RequestTime = 0.f;

	UPROPERTY()
	float LastSeenTime = 0.f;

	UPROPERTY()
	bool bGranted = false;

	UPROPERTY()
	float GrantedTime = -BIG_NUMBER;

	UPROPERTY()
	float GrantedEntryS = -1.f;

	/** Por que no tiene permiso (diagnostico: GLORIETA_ESPERA en el registro) y cuando se escribio por ultima vez. */
	FString DenyWhy;
	float DenyLogTime = -BIG_NUMBER;
};

USTRUCT()
struct FRoundaboutEntryReservation
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<ATrafficCar> Car;

	UPROPERTY()
	float SOnRing = -1.f;

	UPROPERTY()
	float RadiusCm = 900.f;

	UPROPERTY()
	float StartTime = -BIG_NUMBER;

	UPROPERTY()
	float ExpireTime = -BIG_NUMBER;

	UPROPERTY()
	bool bActiveAfterEnter = false;
};

USTRUCT()
struct FRoundaboutExitReservation
{
	GENERATED_BODY()

	UPROPERTY()
	TWeakObjectPtr<ATrafficCar> Car;

	UPROPERTY()
	TWeakObjectPtr<ASplineRoad> ExitLane;

	UPROPERTY()
	float ExitSOnRing = -1.f;

	UPROPERTY()
	float StartTime = -BIG_NUMBER;

	UPROPERTY()
	float ExpireTime = -BIG_NUMBER;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficRoundaboutController : public AActor
{
	GENERATED_BODY()

public:
	ATrafficRoundaboutController();

	virtual void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	ASplineRoad* RingLane = nullptr;

	/** Glorieta de varios carriles: este controlador lleva un carril INTERIOR del anillo. Sus coches eligen salida entre
	 *  las de OuterRing (el carril exterior) y se pasan a el antes de salir; si no hay hueco, dan otra vuelta. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Multicarril")
	ATrafficRoundaboutController* OuterRing = nullptr;

	/** Carriles del anillo que cruza quien entra por este controlador (los exteriores): tambien necesita hueco en ellos. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Multicarril")
	TArray<ATrafficRoundaboutController*> YieldToRings;

	/** Carriles interiores de esta glorieta (solo en el exterior; se rellena en BeginPlay desde OuterRing). */
	UPROPERTY(Transient, VisibleAnywhere, Category="Traffic|Roundabout|Multicarril")
	TArray<ATrafficRoundaboutController*> InnerRings;

	/** Carril de la glorieta: 0 = exterior, k = k-esimo interior. */
	int32 GetRingLevel() const { return OuterRing ? FMath::Max(1, YieldToRings.Num()) : 0; }
	/** Controlador del carril exterior de esta glorieta (el propio si ya lo es). */
	ATrafficRoundaboutController* GetOuterController() { return OuterRing ? OuterRing : this; }
	const ATrafficRoundaboutController* GetOuterController() const { return OuterRing ? OuterRing : this; }
	/** Peso de una salida (1 si no esta en la lista). */
	float GetExitWeight(const ASplineRoad* ExitLane) const;

	/** Contadores (en el exterior, de toda la glorieta) y su volcado al log cada StatsLogIntervalSec (0 = nunca). */
	int32 StatEntered = 0;
	int32 StatExited = 0;
	int32 StatTransfers = 0;
	int32 StatPlans = 0;
	int32 StatPlanArrivals = 0;
	int32 StatPlanLaneOk = 0;
	int32 StatPlanExitKept = 0;
	/** Cortesias en los anillos (coches que empiezan a abrir hueco) y traspasos hechos con el hueco cedido. */
	int32 StatCourtesy = 0;
	int32 StatCededTransfers = 0;
	float StatsNextLogSec = 0.f;
	/** Registro de atascos (solo en el exterior): coches parados en cualquier anillo de la glorieta, desde cuando
	 *  (X) y proximo aviso (Y). GLORIETA_ATASCO a los 20 s parado y despues cada 30 s. */
	TMap<TWeakObjectPtr<const ATrafficCar>, FVector2f> RbxStopped;
	float RbxStuckNextCheckSec = 0.f;
	void RbxCheckStuck();
	/** La linea de ceda de cada entrada, fuera de todos los anillos que cruza: en las dibujadas a mano hasta un anillo interior
	 *  quedaba a 3 m del final y los coches esperaban dentro de la glorieta. */
	void FixStopLines();
	/** Coches de los anillos interiores que pueden pasarse a este (para salir) antes o a la altura de EntryS. */
	bool InnerCarsClear(float EntryS, float CandidateEtaSec, float RequiredSec) const;
	/** Punto de cada acceso mas cercano al anillo y su distancia al final del acceso. */
	const FVector4& GetCrossing(const ASplineRoad* Approach, const ATrafficRoundaboutController* Ring) const;
	mutable TMap<TPair<TWeakObjectPtr<const ASplineRoad>, TWeakObjectPtr<const ATrafficRoundaboutController>>, FVector4> Crossings;
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Debug")
	float StatsLogIntervalSec = 60.f;

	/** Hueco en este anillo para un coche que lo cruza o se incorpora en el punto P (desde otro carril de la glorieta). */
	bool AcceptsGapAt(const ATrafficCar* Candidate, const FVector& P, float CandidateEtaSec, float RequiredSec) const;

	/** Puntos por los que pasa quien entra a este anillo por Approach: donde cruza cada anillo de fuera y donde entra. */
	void GetPathPoints(const ASplineRoad* Approach, TArray<FVector, TInlineAllocator<4>>& Out) const;
	/** Otro coche con permiso anterior (en cualquier anillo de esta glorieta) que aun va a pasar a menos de RadiusCm de alguno
	 *  de esos puntos. Sin esto, dos coches de accesos o carriles distintos entraban a la vez y se cruzaban dentro: quien va
	 *  al anillo interior solo miraba a los que ya circulaban por los anillos que cruza. */
	bool HasGrantedConflict(const ATrafficCar* Candidate, const ASplineRoad* Approach, const TArray<FVector, TInlineAllocator<4>>& Points,
		float RadiusCm, float MyGrantTime) const;
	/** Coche con permiso de entrada (en cualquier anillo de esta glorieta), aun en su acceso, que llega en menos de MaxEtaSec
	 *  y cuyo recorrido pasa a menos de RadiusCm de P. Para quien se pasa de un anillo a otro en P. */
	bool HasPendingEntryNear(const ATrafficCar* Candidate, const FVector& P, float RadiusCm, float MaxEtaSec) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	TArray<FRoundaboutEntry> Entries;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	TArray<FRoundaboutExit> Exits;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float MinEntryGapFrontCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float MinEntryGapBackCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float GrantTimeoutSec = 3.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RecheckCooldownSec = 0.15f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	bool bDebugRoundabout = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float MinEntryTimeGapFrontSec = 1.10f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float MinEntryTimeGapBackSec = 1.35f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryGrantHoldSec = 0.85f;

	/** Hueco critico (s): el coche que circula por el anillo debe tardar al menos esto en llegar al punto de
	 *  entrada (glorieta de un carril: 4-5 s en la bibliografia). No se aplica si ese coche va casi parado. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryCriticalGapSec = 4.5f;

	/** Proporcion de coches que cambian de sentido (salen por el mismo ramal por el que entran, vuelta casi entera).
	 *  El resto se reparte a partes iguales entre las demas salidas. Antes era un tercio en una glorieta de tres ramales. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Routing", meta=(ClampMin="0", ClampMax="1"))
	float UTurnShare = 0.05f;

	/** Tiempo de seguimiento de referencia (s) entre dos entradas seguidas del mismo acceso (~2,6 s en glorietas de un
	 *  carril). No se impone: sale del avance de la cola; sirve para validar la capacidad (escenario glorietasat). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float FollowUpTimeSec = 2.6f;

	/** Con permiso y a menos de esta distancia de la linea de ceda, el coche ya esta comprometido y no lo pierde
	 *  (antes se retiraba y se quedaba parado a medio incorporar). Mas lejos solo lo pierde si el hueco cae por
	 *  debajo de la mitad del critico. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryCommitDistanceCm = 300.f;

	/** Desde que distancia antes de la linea de ceda se decide el permiso (cm). Un conductor ve el anillo
	 *  libre desde antes y no se detiene; el hueco exigido incluye lo que tarda en llegar a la linea. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryLookAheadCm = 1500.f;

	/** Ocupacion maxima del anillo para conceder entradas nuevas: un coche por cada RingSpacingPerCarCm de anillo
	 *  (MaxRingOccupancy > 0 la fija a mano). Sin limite, en saturacion el anillo se llenaba hasta formar una cola
	 *  circular y se bloqueaba. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RingSpacingPerCarCm = 1500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	int32 MaxRingOccupancy = 0;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryReservationCm = 800.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	int32 MaxNewGrantsPerTick = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float EntryGrantMaxDistanceCm = 750.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float EntryGrantedReservationRadiusCm = 1000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float EntryActiveReservationRadiusCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float EntryActiveClearDistanceCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float EntryActiveMaxHoldSec = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float ExitReservationRadiusCm = 1000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Reservation")
	float ExitReservationHoldSec = 2.0f;

	void RegisterApproachingVehicle(ATrafficCar* Car, ASplineRoad* Approach, ASplineRoad* DesiredExit);
	void NotifyVehicleEntered(ATrafficCar* Car);
	bool HasEnterPermission(const ATrafficCar* Car) const;
	bool ShouldVehicleStop(const ATrafficCar* Car) const;

	float GetEntrySForApproach(const ASplineRoad* Approach) const;
	float GetExitSForExitLane(const ASplineRoad* ExitLane) const;
	/** Comprobacion de hueco sobre el anillo propio en EntryS (sitio delante y llegada de los de detras). */
	bool GapOnRing(const ATrafficCar* Candidate, const ASplineRoad* Approach, float EntryS, float CandidateEtaSec, float RequiredSec) const;
    bool IsHeadVehicle(const ATrafficCar* Car) const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Roundabout")
	void AutoComputeEntryExitSFromSplinePoints();

	UFUNCTION(BlueprintCallable, Category="Traffic|Roundabout")
	void DebugDrawEntryExitPoints() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Debug")
	bool bAutoComputeSOnBeginPlay = true;

	bool TryAcquireExitReservation(ATrafficCar* Car, ASplineRoad* ExitLane);
	bool HasExitReservation(const ATrafficCar* Car, const ASplineRoad* ExitLane) const;
	void ReleaseExitReservation(ATrafficCar* Car);
	void NotifyVehicleExitedRing(ATrafficCar* Car);
	/** Motivo del ultimo "no" de una comprobacion de hueco (diagnostico). */
	const FString& GetLastWhy() const { return LastWhy; }

protected:
	virtual void BeginPlay() override;

private:
	UPROPERTY()
	TArray<FRoundaboutRequest> Requests;

	void Evaluate();
	void Cleanup();
	bool CanEnterAtS(float EntryS, const ATrafficCar* Candidate, float GapScale = 1.f) const;
	bool IsEntryReservedByAnotherRequest(const FRoundaboutRequest& CandidateReq, float EntryS) const;

	FRoundaboutRequest* FindRequest(ATrafficCar* Car);
	const FRoundaboutRequest* FindRequestConst(const ATrafficCar* Car) const;
    ATrafficCar* GetHeadVehicleForApproach(ASplineRoad* Approach) const;
    float GetDistanceToEnd(const ATrafficCar* Car, const ASplineRoad* Lane) const;

	UPROPERTY()
	TArray<FRoundaboutEntryReservation> EntryReservations;

	UPROPERTY()
	TArray<FRoundaboutExitReservation> ExitReservations;

	float GetRingLength() const;
	float NormalizeRingS(float S) const;
	float CircularDistanceOnRing(float A, float B) const;
	float ForwardDeltaOnRing(float FromS, float ToS) const;

	void CleanupReservations();
	void AddOrRefreshEntryReservation(ATrafficCar* Car, float EntryS, bool bActiveAfterEnter);
	void ReleaseEntryReservation(ATrafficCar* Car);

	bool IsRingAreaReserved(float CenterS, float RadiusCm, const ATrafficCar* IgnoreCar) const;
	bool IsRequestCloseEnoughToEntry(const FRoundaboutRequest& Req) const;

	/** Aceptacion de huecos (como en microsimulacion): el primer coche del anillo que de verdad llega al punto de
	 *  conflicto (los que van a salir antes no cuentan) debe tardar al menos el hueco critico (o el de seguimiento)
	 *  mas lo que tarda el candidato en llegar a la linea; y debe haber sitio para quedar entero dentro del anillo. */
	bool AcceptsGap(const FRoundaboutRequest& Req, float EntryS, float GapScale) const;

	/** Motivo del ultimo "no" de una comprobacion de hueco (GapOnRing, InnerCarsClear, HasGrantedConflict). Diagnostico. */
	mutable FString LastWhy;

	/** Hora de la ultima entrada al anillo desde cada acceso (para el tiempo de seguimiento). */
	TMap<TWeakObjectPtr<const ASplineRoad>, float> LastEntryTimeByApproach;

	/** Ultimo coche que entro al anillo desde cada acceso (lider del peloton que le sigue). */
	TMap<TWeakObjectPtr<const ASplineRoad>, TWeakObjectPtr<const ATrafficCar>> LastEntryCarByApproach;
	/** El coche ya ha pasado la linea de ceda del acceso (esta en la boca de la glorieta). */
	bool IsPastEntryLine(const FRoundaboutRequest& Req, bool bIncludeStopDistance = false) const;
};