#pragma once

#include "CoreMinimal.h"
#include "WheeledVehiclePawn.h"
#include "ChaosVehicleMovementComponent.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "ChaosVehicleWheel.h"
#include "Objects/SplineRoad.h"
#include "Objects/TrafficPhysicsTuning.h"
#include "Objects/TrafficEngineSound.h"
struct FTrafficEngineVoiceConfig;

#include "TrafficCar.generated.h"

class ATrafficPoolManager;
class ATrafficIntersectionController;
class ATrafficRoundaboutController;

UENUM(BlueprintType)
enum class EUpdateMode : uint8
{
	Register,
	Update
};

UENUM(BlueprintType)
enum class ELaneChangeState : uint8
{
	None,
	WaitingMerge,
	Changing,
	Cooldown
};

// Intersections
UENUM(BlueprintType)
enum class EIntersectionTurnType : uint8
{
    Unknown,
    Right,
    Straight,
    Left
};

UENUM(BlueprintType)
enum class EIntersectionDriveState : uint8
{
	None,
	Approaching,
	WaitingPermission,
	Entering,
	Crossing,
	Leaving
};

UENUM(BlueprintType)
enum class ERoundaboutDriveState : uint8
{
	None,
	Approaching,
	WaitingGap,
	Entering,
	Circulating,
	Leaving
};

/** Quien conduce el coche. La IA percibe igual a todos (listas de carril y registro); solo los de la IA deciden. */
UENUM(BlueprintType)
enum class ETrafficCarControl : uint8
{
	AI,
	/** El jugador conduce este mismo coche (coche de pruebas con teclado o con guion). */
	PlayerDriven UMETA(DisplayName="Jugador (este coche)"),
	/** Doble invisible de un vehiculo externo (p.ej. el de DRIVE_InteractionSystem): copia su posicion y velocidad. */
	PlayerProxy UMETA(DisplayName="Doble de un vehiculo externo")
};

UENUM(BlueprintType)
enum class ETrafficEmergencyState : uint8
{
    None,
    BrokenDown,
    WaitingPolice,
    BeingFixed,
    Resolved
};

UENUM(BlueprintType)
enum class ETrafficVehicleType : uint8
{
	Car			UMETA(DisplayName="Turismo"),
	Van			UMETA(DisplayName="Furgoneta"),
	Truck		UMETA(DisplayName="Camion")
};

UENUM(BlueprintType)
enum class ETrafficRoadSpeedProfile : uint8
{
	City		UMETA(DisplayName="Ciudad"),
	Road		UMETA(DisplayName="Carretera"),
	Highway		UMETA(DisplayName="Autovia")
};

USTRUCT(BlueprintType)
struct FTrafficVehicleSpeedProfile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float DefaultMaxSpeedKmh = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float MaxSpeedKmh = 32.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float MinSpeedKmh = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float SpeedLimitKmh = 50.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float RandomMinSpeedKmh = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float RandomMaxSpeedKmh = 32.f;
};

/**
 * Foto de la decision longitudinal de un coche en su ultimo Tick (para depuracion/benchmark).
 * Cada termino es la velocidad maxima (km/h) que impone ese factor; la objetivo es el minimo
 * mas las "anulaciones" (flags).
 */
struct FTrafficCarDiagnostics
{
	uint64 Frame = 0;

	float FreeKmh = 0.f;          // min(MaxSpeedKmh, limite del carril)
	float CurvatureKmh = 0.f;
	float IntersectionKmh = 0.f;
	float RoundaboutKmh = 0.f;
	float ObstacleKmh = 0.f;
	float FollowKmh = 0.f;        // IDM respecto al lider
	float EndOfLaneKmh = 0.f;
	float TargetKmh = 0.f;        // tras suavizado
	// Resto de topes (registro GLORIETA_LENTO): minimo de crucero, objetivo antes del minimo, objetivo final (tras
	// sensor y arranque), incorporacion, vecino de autovia y giro hacia el carril.
	float MinKmh = 0.f;
	float RawKmh = 0.f;
	float DesiredKmh = 0.f;
	float MergeCapKmh = 0.f;
	float NeighborCapKmh = 0.f;
	float TurnCapKmh = 0.f;
	float RbxCourtesyKmh = 0.f;

	bool bHasLeader = false;
	float LeaderGapCm = 0.f;
	float LeaderSpeedKmh = 0.f;
	float LeaderTTCSec = 0.f;

	bool bEmergencyState = false;       // averia / esperando policia / reparando
	bool bEndStop = false;              // fin de carril sin continuacion
	bool bEmergencyBrake = false;       // frenazo por TTC / hueco minimo
	bool bMergeYieldBrake = false;      // cediendo en incorporacion forzada
	bool bCooperatingAtMerge = false;
	bool bManagedIntersectionStop = false;
	bool bRoundaboutStop = false;
	bool bObstacleStopZone = false;
	bool bObstacleQueueWaiting = false;
	bool bCloseLeaderFullStop = false;
	bool bObstacleEmergencyStop = false;
	bool bPostTransitionCap = false;
	bool bTickEarlyExit = false;        // el Tick salio antes de llegar a los pedales

	/** Rama que fijo los pedales este tick: 0 salida temprana, 1 TTC, 2 cede incorporacion,
	 *  3 coopera incorporacion, 4 controlador normal, 5 freno de parada (objetivo ~0). */
	uint8 PedalPath = 0;
	float BrakeOut = 0.f;

	// Sensor frontal (coches que invaden la trayectoria, de cualquier carril).
	float SensorKmh = 0.f;
	float SensorGapCm = 0.f;
	FString SensorBlocker;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficCar : public AWheeledVehiclePawn
{
	GENERATED_BODY()

public:
	ATrafficCar();
	virtual void Tick(float DeltaTime) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|VehicleType")
	ETrafficVehicleType VehicleType = ETrafficVehicleType::Car;

	UFUNCTION(BlueprintPure, Category="Traffic|VehicleType")
	bool IsHeavyVehicle() const
	{
		return VehicleType == ETrafficVehicleType::Van || VehicleType == ETrafficVehicleType::Truck;
	}

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic")
	ASplineRoad* DefaultSpline = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic")
	ASplineRoad* SplineActor = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic")
	ATrafficCar* VehicleLeader = nullptr;

	// ================= Velocidades =================

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float DefaultMaxSpeedKmh = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float MaxSpeedKmh = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float MinSpeedKmh = 5.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float SpeedLimitKmh = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float HeadroomKmh = 5.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Speed")
	float TargetSpeedKmh = 0.f;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Debug")
	float YawDelta = 0.f;

	/** Aceleracion lateral maxima (cm/s^2) para el giro que queda hasta el punto de mira del volante.
	 *  Limita la velocidad cuando el coche aun tiene que girar fuerte (salidas de cruce, reincorporaciones). 0 = desactivado. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed", meta=(ClampMin="0"))
	float PursuitTurnLateralAccelCmps2 = 300.f;

	/** Radio de giro (cm) que pide ahora el seguimiento del punto de mira (pure pursuit). */
	float LastPursuitTurnRadiusCm = BIG_NUMBER;

	/** Ganancia (volante por metro y segundo) de la integral lenta del desvio lateral, solo a velocidad de autovia.
	 *  Quita el error estacionario del controlador en curvas largas (sin ella, ~0,4 m hacia fuera a 115 km/h en R=750 m). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering", meta=(ClampMin="0"))
	float SteerIntegralGain = 0.012f;

	/** Desvio lateral respecto al centro del carril (cm, + derecha) medido en el ultimo calculo de volante. */
	float LastCrossTrackCm = 0.f;
	float SteerIntegral = 0.f;

	// ===== Autovia: normas de circulacion interurbana para los cambios de carril =====
	// Circular por la derecha y volver a ella de uno en uno, adelantar por la izquierda, no adelantar por la derecha,
	// intermitente antes de moverse, facilitar las incorporaciones y camiones fuera del carril izquierdo (3+ carriles).
	// La decision es MOBIL (Kesting/Treiber/Helbing) con la variante europea. Solo en vias de varios carriles con
	// limite >= HighwayRulesMinLimitKmh; en ciudad (uso libre de carriles, art. 33 RGC) sigue la logica urbana.

	/** Limite (km/h) a partir del cual se aplican las normas de autovia en vias de varios carriles. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float HighwayRulesMinLimitKmh = 70.f;

	/** MOBIL: ventaja minima (m/s^2) para cambiar de carril. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float MobilThreshold_ms2 = 0.2f;

	/** MOBIL: sesgo hacia la derecha (m/s^2). Ir a la izquierda exige esta ventaja de mas; a la derecha se va aunque
	 *  se pierda esto. Los vehiculos pesados lo duplican. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float MobilKeepRightBias_ms2 = 0.3f;

	/** MOBIL: frenada maxima (m/s^2) que el cambio puede imponer al que queda detras en el carril destino. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0.5"))
	float MobilSafeDecel_ms2 = 4.0f;

	/** MOBIL: cortesia media (0 egoista, 1 altruista); cada conductor se desvia segun su caracter. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0", ClampMax="1"))
	float MobilPoliteness = 0.3f;

	/** Ventaja extra (m/s^2) para dejar el carril derecho libre a quien se incorpora por el de aceleracion (art. 72). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float MergeCourtesy_ms2 = 0.6f;

	/** Segundos de intermitente antes de empezar a moverse: conductor decidido .. prudente. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	FVector2D HighwaySignalLeadSec = FVector2D(1.5f, 3.0f);

	/** Con el intermitente puesto, si el hueco no aparece en este tiempo se desiste. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float HighwaySignalMaxWaitSec = 8.f;

	/** Tiempo minimo entre dos cambios de carril en autovia (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float HighwayMinTimeBetweenChangesSec = 4.f;

	/** Por debajo de esta velocidad del carril izquierdo se puede ir mas rapido por la derecha (circulacion en paralelo
	 *  por densidad, art. 82.2 RGC); por encima no se adelanta por la derecha. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Autovia", meta=(ClampMin="0"))
	float NoRightOvertakeMinKmh = 60.f;

	/** Normas de autovia activas en el carril actual. */
	bool IsOnHighwayRules() const;

	/** Carril al que el conductor ya senaliza con el intermitente antes de moverse (autovia), o nullptr. */
	const ASplineRoad* GetHighwaySignalLane() const { return HighwayIntentLane; }

	// ===== Sensor frontal =====
	// Capa de seguridad independiente de los carriles: recorre la trayectoria de los proximos metros (carril
	// actual y, si se acaba, el siguiente) y frena por cualquier coche que la invada, sea del carril que sea
	// (incorporaciones a glorietas, cruces, carriles que confluyen). La IA por carriles solo ve a su lider.

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor")
	bool bUseForwardSensor = true;

	/** Alcance: distancia de frenado comoda + este tiempo a la velocidad actual (s). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor", meta=(ClampMin="0"))
	float SensorLookAheadSec = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor", meta=(ClampMin="0"))
	float SensorMinLookAheadCm = 1200.f;

	/** Margen lateral sobre las semianchuras de los dos coches (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor", meta=(ClampMin="0"))
	float SensorLateralMarginCm = 30.f;

	/** Deceleracion con la que se calcula la velocidad segura hasta el obstaculo (cm/s^2). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor", meta=(ClampMin="50"))
	float SensorComfortDecelCmps2 = 450.f;

	/** Distancia a la que se queda parado detras del coche detectado (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Sensor", meta=(ClampMin="0"))
	float SensorStandstillGapCm = 200.f;

	/** Ultimo coche por el que frena el sensor y distancia a el por la trayectoria (para resolver bloqueos mutuos). */
	UPROPERTY(Transient)
	TObjectPtr<ATrafficCar> SensorBlocker = nullptr;
	float SensorGapCm = BIG_NUMBER;

	/** Velocidad maxima (cm/s) que permite el sensor (BIG_NUMBER si la trayectoria esta libre). */
	float ComputeForwardSensorCapCmps(float CurrentSpeedCmps);
	float GetForwardSensorCapCmps(float CurrentSpeedCmps);
	double LastSensorSec = -1.0;
	float LastSensorCapCmps = BIG_NUMBER;

	UPROPERTY(BlueprintReadOnly, Category="Traffic|Debug")
	FVector OffsetTangentLocation = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	bool bRandomizeMaxSpeedOnBeginPlay = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float RandomMinSpeedKmh = 15.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed")
	float RandomMaxSpeedKmh = 25.f;

	// ================= Utilidades BP =================

	UFUNCTION(BlueprintCallable, BlueprintPure, Category="Traffic|Speed")
	float GetForwardSpeedKmh() const;

	UFUNCTION(BlueprintCallable, BlueprintPure, Category="Traffic|Speed")
	float GetForwardSpeedMs() const;

	/**
	 * Velocidad longitudinal en cm/s. Respeta el modo cinematico del LOD de simulacion.
	 * Usar SIEMPRE esto en lugar de MoveComp->GetForwardSpeed().
	 */
	float GetForwardSpeedCmps() const;

	/**
	 * Distancia a lo largo de Spline de la posicion actual de este coche.
	 * Cacheada por frame y por spline: la posicion del actor no cambia durante la fase de Tick
	 * (la fisica se integra despues), asi que varias consultas en el mismo frame comparten el
	 * resultado de FindInputKeyClosestToWorldLocation, que es caro.
	 */
	float GetCachedDistanceAlongSpline(const USplineComponent* Spline) const;

	// ================= LOD de simulacion =================

	/** true si el coche esta en modo cinematico (sin fisica Chaos) por estar lejos del jugador. */
	UFUNCTION(BlueprintPure, Category="Traffic|LOD")
	bool IsKinematicLOD() const { return bKinematicLOD; }
	/** Lleva mas de Seconds metido dentro de otro coche (no puede volver a la fisica sin salir despedido). */
	bool IsMountedOnOtherCar(float Seconds) const;

	/** Cambia entre fisica Chaos completa (false) y movimiento cinematico (true). */
	void SetKinematicLOD(bool bEnable);

	/** Tiempo de mundo del ultimo paso de cinematico a fisica (<0 si nunca). */
	double GetLastPhysicsResumeSec() const { return LastPhysicsResumeSec; }

	/** Impide que el LOD ponga este coche en modo cinematico (p.ej. coches de emergencia en escena). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LOD")
	bool bNeverUseKinematicLOD = false;

	// ===== Jugador =====
	/** Quien conduce: la IA, el jugador con este coche o un vehiculo externo (doble). Fijar antes de BeginPlay. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Player")
	ETrafficCarControl ControlMode = ETrafficCarControl::AI;

	bool IsPlayerControlled() const { return ControlMode != ETrafficCarControl::AI; }

	/** Doble: copia la posicion, el giro y la velocidad del vehiculo externo (cada frame). */
	void UpdatePlayerProxy(const FVector& Location, const FRotator& Rotation, const FVector& Velocity);

	/** Coche del jugador (cualquier modo): carril en el que va y su entrada en la lista de ese carril. */
	void UpdatePlayerLane(float DeltaTime);

	/** Pedales y volante del jugador (coche de pruebas). Entradas en bruto, sin la compensacion de la IA. */
	void SetPlayerInputs(float Throttle, float Brake, float Steer, bool bHandbrake);

	/** El doble devuelve la velocidad del vehiculo que copia (sin simulacion propia). */
	virtual FVector GetVelocity() const override;

	/** Perfil de fisica realista (agarre, ABS, frenos, caja, centro de masas) que se aplica al crear el coche. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Physics")
	FTrafficPhysicsTuning PhysicsTuning;

	/** Sonido del motor (sintesis procedural; las voces las reparte UTrafficAudioSubsystem entre los coches cercanos). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound")
	FTrafficEngineSoundProfile EngineSound;

	/** Motor para el sintetizador: tipo (del perfil o deducido de Chaos), ralenti, corte, escape y volumen. */
	FTrafficEngineVoiceConfig BuildEngineVoiceConfig() const;

	/** Estado para el sonido: rpm (de Chaos; en cinematico, de la velocidad y la marcha), carga (acelerador) y km/h. */
	void GetEngineSoundInput(float& OutRpm, float& OutLoad, float& OutSpeedKmh) const;

	/** Aplica PhysicsTuning sobre la instancia (Chaos). bForce: volver a aplicarlo aunque ya se hiciera. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Physics")
	void ApplyPhysicsTuning(bool bForce = false);

	/** Si esta activo, VehicleLengthCm se mide al empezar con la caja del mesh (el Blueprint del Leon dice 600 cm y
	 *  el coche mide ~440: huecos, lineas de parada y huella del sensor desplazados 80 cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic")
	bool bMeasureVehicleLengthFromMesh = true;

	void MeasureVehicleLengthFromMesh();

	/** Caja del vehiculo entero en el espacio de la malla esqueletica, sin su escala. En los coches con carroceria
	 *  Nanite la esqueletica solo trae las ruedas, asi que se le unen las mallas con la etiqueta TrafficVisual
	 *  (carroceria y cristales). El remolque no cuenta: va con transformacion absoluta. */
	static FBox GetVisualBoxInMeshSpace(const USkeletalMeshComponent* SkMesh);

	bool IsPhysicsTuningApplied() const { return bPhysicsTuningApplied; }

	/** Diagnostico: la salida elegida de la glorieta esta bloqueada (cola en el carril de salida). */
	bool DebugIsRoundaboutExitBlocked() const { float Gap = 0.f; return IsDesiredRoundaboutExitBlocked(Gap); }
	bool DebugRoundaboutDistanceToExit(float& OutDistCm, float& OutExitS) const { return GetRoundaboutDistanceToDesiredExit(OutDistCm, OutExitS); }

	bool bPhysicsTuningApplied = false;

	// Cambio de marchas de la IA (FTrafficPhysicsTuning::bAIShiftSchedule).
	bool bAIGearboxActive = false;
	float AIShiftPedal = 0.f;
	float AILastShiftSec = -100.f;
	/** Parado: primera. En marcha (si bAIGearboxActive): sube/baja segun rpm y pie del conductor. */
	void UpdateAIGearbox(float DeltaTime);

	// Agarre de frenada (FTrafficPhysicsTuning::BrakingTireMu): activo mientras frena fuerte.
	bool bBrakingGripActive = false;
	/** Eje de cada rueda (1 = delantera) segun la posicion de los huesos, calculado en ApplyPhysicsTuning. */
	TArray<uint8> TuningWheelIsFront;
	/** Cambia el rozamiento de las ruedas al de frenada al pisar fuerte el freno y lo devuelve al de cada eje al soltar. */
	void UpdateBrakingGrip();
	/** Rozamiento de cada eje (FrontTireMu/RearTireMu) en todas las ruedas, o el de frenada. */
	void ApplyTireFriction(bool bBraking);

	/** Uso interno de UTrafficVehicleRegistrySubsystem (deduplicacion en iteraciones). */
	uint32 RegistryVisitStamp = 0;

	/** Decision longitudinal del ultimo Tick (depuracion / benchmark). */
	const FTrafficCarDiagnostics& GetDiagnostics() const { return Diag; }

	/** Registro de glorietas: vuelca por que este coche lleva StoppedSec parado en un anillo (lo llama el controlador). */
	void RbxLogStuck(float StoppedSec, bool bSlow = false) const;

	FTrafficCarDiagnostics Diag;

	UFUNCTION(BlueprintPure, Category="Traffic|Speed")
	float GetPreviewedLaneSpeedLimitKmh() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|LimitPreview")
	float SpeedLimitPreviewMinCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|LimitPreview")
	float SpeedLimitPreviewMaxCm = 12000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|LimitPreview")
	float SpeedLimitPreviewTimeSec = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|LimitPreview")
	float SpeedLimitPreviewDecelCmps2 = 180.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed Profiles")
	FTrafficVehicleSpeedProfile CitySpeedProfile;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed Profiles")
	FTrafficVehicleSpeedProfile RoadSpeedProfile;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed Profiles")
	FTrafficVehicleSpeedProfile HighwaySpeedProfile;

	UFUNCTION(BlueprintCallable, Category="Traffic|Speed Profiles")
	void ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile Profile);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|Smoothing")
	float TargetSpeedInterpUpCmps = 180.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed|Smoothing")
	float TargetSpeedInterpDownCmps = 320.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Speed|Smoothing")
	float SmoothedTargetSpeedCmps = 0.f;

	/** Objetivo del tick anterior (para el freno anticipado cuando el objetivo baja). */
	float PrevPedalTargetCmps = -1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Control|Smoothing")
	float ThrottleInterpSpeed = 2.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Control|Smoothing")
	float BrakeInterpSpeed = 3.5f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Control|Smoothing")
	float SmoothedThrottleInput = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Control|Smoothing")
	float SmoothedBrakeInput = 0.f;

	UFUNCTION(BlueprintCallable)
	ASplineRoad* FindNearestSpline(const TArray<ASplineRoad*>& SplineActors);

	UFUNCTION(BlueprintCallable)
	float CalculateSteeringInput(const ASplineRoad* SplineRoad);

	UFUNCTION(BlueprintCallable)
	float CalculateBrakeInput(const ASplineRoad* SplineRoad, const FVector OriginLocation);

	UFUNCTION(BlueprintCallable)
	void GatherVehicleData(EUpdateMode Mode);

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void ActivateFromPool(ASplineRoad* InRoad, float InDistanceAlongSplineCm, ATrafficPoolManager* InPoolOwner);

	/** Pone el coche ya en marcha a esta velocidad (cm/s) por su carril, justo despues de activarlo: escenarios de
	 *  autovia (sin esto cada coche arrancaba parado y los caudales no pasaban de ~700 veh/h por carril). */
	void SetInitialForwardSpeed(float SpeedCmps);

	/** Progreso de la maniobra de cambio de carril (0..1; 1 sin maniobra). */
	float GetLaneChangeProgress() const { return LaneChangeProgress; }

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void DeactivateToPool();

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void RequestReturnToPool();

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void ResetTrafficState();

	UFUNCTION(BlueprintPure, Category="Traffic|Pool")
	bool IsPoolActive() const { return bPoolActive; }

	/** Cambio de carril / incorporacion en curso o reservas activas (usado por el registro). */
	bool HasLaneActivity() const
	{
		return LaneChangeState != ELaneChangeState::None ||
			bMergeReservationGranted ||
			bOwnsMergeSlot ||
			ReservedMergeTargetS >= 0.f ||
			PendingTargetLane != nullptr ||
			PreviousSpline != nullptr;
	}

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void ActivateFromPoolAtTransform(const FTransform& SpawnTransform, ATrafficPoolManager* InPoolOwner);

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void RebindToNearestSplineFromCurrentLocation();

	// ================= Debug =================

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Debug")
	bool DebugBrake = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Debug")
	bool DebugSteering = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Debug")
	bool DebugFollowing = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Debug")
	bool bDebugLaneChange = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Debug")
	float DebugLaneChangeDuration = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Debug")
	float DebugLaneChangeSphereRadius = 25.f;

	void DebugDrawLaneCandidate(const class ASplineRoad* TargetLane,
		float S_Target,
		const class ATrafficCar* Pred,
		const class ATrafficCar* Succ,
		bool bSafeFront, bool bSafeBack, bool bBackComfortOK,
		float tF, float tB, float Gain_ms) const;

	// ================= Steering =================

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float K_CTE = 0.04f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float K_Heading = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float K_Pure = 0.7f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float MaxSteerDeg = 30.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float MinLookDistCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float MaxLookDistCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float MinLookTime = 0.9f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float MaxLookTime = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float EpsV_Cmps = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float ALatMax_Cmps2 = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float WheelbaseCm = 270.f;

	// ================= Following =================

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed")
	float AccelGain = 0.06f;

	/** Termino integral del acelerador (por km/h de error y segundo). Chaos eleva el acelerador al cuadrado (un 0,33 son
	 *  un 11 % de par): con solo el proporcional el coche se quedaba en equilibrio por debajo del objetivo cuando hace
	 *  falta mucho acelerador para mantener la velocidad (63 km/h con objetivo 116 en autovia). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Control", meta=(ClampMin="0"))
	float ThrottleIntegralGain = 0.03f;

	/** Parte integral acumulada del acelerador. */
	float ThrottleIntegral = 0.f;

	// ---- Controlador de pedales (aceleracion deseada -> acelerador/freno) ----

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(ToolTip="EXPERIMENTAL. Controlador por aceleracion: el IDM (+ACC) se evalua a horizonte PedalTrackingTimeSec y la aceleracion deseada se convierte en pedal con feedforward + integral y limite de jerk. Sigue el IDM de verdad, por lo que deja los huecos de IDM_DesiredTimeHeadwaySec; en el benchmark da menos velocidad media que el control P y necesita reajustar los parametros IDM."))
	bool bUseFeedforwardPedalController = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(ToolTip="Frenada TTC graduada: en vez de freno a fondo, frena lo necesario para igualar la velocidad del lider, y solo si supera la frenada comoda. A fondo si el hueco es menor que la mitad de MinGapCm."))
	bool bGradedTTCBrake = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="0.2", ClampMax="3.0",
			ToolTip="Constante de tiempo (s) para alcanzar la velocidad objetivo. Menor = mas reactivo."))
	float PedalTrackingTimeSec = 0.6f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="50",
			ToolTip="Aceleracion aproximada (cm/s^2) con el acelerador a fondo. Escala el feedforward; la integral corrige el error."))
	float PedalFullThrottleAccelCmps2 = 400.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="100",
			ToolTip="Deceleracion aproximada (cm/s^2) con el freno a fondo."))
	float PedalFullBrakeDecelCmps2 = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="0.2",
			ToolTip="Tiempo integral (s): compensa rozamiento, pendientes y diferencias entre coches."))
	float PedalIntegralTimeSec = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="0.1",
			ToolTip="Maxima subida del acelerador por segundo (limita el jerk)."))
	float PedalThrottleRatePerSec = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="0.1",
			ToolTip="Maxima subida del freno por segundo en conduccion normal (las emergencias no se limitan)."))
	float PedalBrakeRatePerSec = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Speed|Pedals",
		meta=(EditCondition="bUseFeedforwardPedalController", ClampMin="0.1",
			ToolTip="Velocidad con la que se suelta un pedal (por segundo)."))
	float PedalReleaseRatePerSec = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Steering")
	float LaneCenterOffsetCm = 0.f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float DesiredHeadwaySec = 1.2f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float MinGapCm = 400.f;

	UPROPERTY(EditAnywhere, Category="AI|Following",
		meta=(
			ToolTip = "Comfortable deceleration used to compute allowed speed near lane end and when following. Higher values brake harder.",
			Units="cm/s^2",
			ClampMin="50.0", ClampMax="900.0",
			DisplayName="Confortable Decel (cm/s^2)"
		))
	float ComfortableDecelCmps2 = 300.f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float MaxAccelCmps2 = 250.f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float VehicleLengthCm = 450.f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float MaxFollowSightCm = 8000.f;

	/** Ademas, el lider se ve hasta estos segundos por delante a la velocidad actual (tope FollowSightMaxCm): a 120 km/h
	 *  con 80 m fijos un coche parado obligaba a una frenada de emergencia; una persona lo ve a 150-200 m y frena antes. */
	UPROPERTY(EditAnywhere, Category="AI|Following", meta=(ClampMin="0"))
	float FollowSightSec = 5.f;

	UPROPERTY(EditAnywhere, Category="AI|Following", meta=(ClampMin="0"))
	float FollowSightMaxCm = 20000.f;

	/** Distancia hasta la que se ve al lider ahora mismo. */
	float GetFollowSightCm() const;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float TTCBrakeSec = 1.2f;

	UPROPERTY(EditAnywhere, Category="AI|Following")
	float LeaderSpeedFloorKmh = 3.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Following|Auto",
		meta=(ToolTip = "Si está activo, ComfortableDecelCmps2, IDM_ComfortableDecelCmps2, MinGapCm e IDM_MinGapCm se recalculan a partir de la masa, el par de freno y las ruedas reales del vehiculo (MoveComp) al activarse, en vez de usar los valores puestos a mano."))
	bool bAutoDeriveBrakingParams = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="AI|Following|Auto",
		meta=(EditCondition="bAutoDeriveBrakingParams", ClampMin="0.1", ClampMax="1.0",
			ToolTip = "Fraccion de la deceleracion maxima teorica (par de freno vs agarre) que se usa como frenado 'comodo' de seguimiento."))
	float ComfortableDecelFactor = 0.55f;

	/** Deceleracion maxima teorica en cm/s^2, limitada por el minimo entre par de freno/masa y agarre de neumatico, leida de MoveComp. */
	UFUNCTION(BlueprintCallable, Category="AI|Following|Auto")
	float ComputeMaxAchievableDecelCmps2() const;

	/** Hueco minimo de seguimiento derivado de la longitud del vehiculo y su distancia de frenado real. */
	UFUNCTION(BlueprintCallable, Category="AI|Following|Auto")
	float ComputeAutoMinGapCm() const;

	/** Aplica ComputeMaxAchievableDecelCmps2/ComputeAutoMinGapCm sobre los parametros de frenado si bAutoDeriveBrakingParams esta activo. */
	void ApplyAutoBrakingParams();

	// -------- Parada final de carril --------

	UPROPERTY(EditAnywhere, Category="AI|Stop")
	float StopMarginCm = 800.f;

	/** Carril que se pierde: frenada (cm/s2) para parar al final si no hay hueco, y lo que deja libre hasta el final. */
	static constexpr float MergeEndDecelCmps2 = 400.f;
	static constexpr float MergeEndStopMarginCm = 300.f;
	/** Incorporacion sin sitio para ir a la par (llega en curva o es corta): se hace como un ceda el paso, en su final. */
	bool IsYieldMergeLane() const;
	/** Hay hueco en el carril destino (y en los que llevan a el) para salir del ceda. Se recalcula unas veces por segundo. */
	bool IsYieldMergeClear() const;
	mutable TWeakObjectPtr<const ASplineRoad> YieldMergeRoad;
	mutable bool bYieldMergeRoad = false;
	/** Hasta donde se puede llegar por el carril sin pisar el otro. */
	mutable float YieldMergeStopS = 0.f;
	mutable bool bYieldMergeClear = false;
	mutable double YieldMergeCheckSec = -1.0;
	mutable double YieldMergeWaitSec = -1.0;
	/** Nadie llega al punto de incorporacion desde el trozo anterior del carril destino. */
	bool IsMergeClearBehind(const ASplineRoad* TargetLane) const;

	// -------- Incorporaciones, modelo unico (TrafficCar_Merge.cpp) --------
	struct FMergeNeighbor
	{
		const ATrafficCar* Car = nullptr;
		/** Parachoques a parachoques respecto a mi posicion en el carril destino; < 0 = a mi altura. */
		float GapCm = BIG_NUMBER;
		float SpeedCmps = 0.f;
	};
	static bool IsNewMergeModel();
	static void ResetMergeStats();
	/** Carril de aceleracion (va al lado del destino) frente a cuna o curva (se entra al final, en StopS). */
	static bool IsMergeParallelLane(const ASplineRoad* Lane, float* OutStopS = nullptr);
	/** Donde estaria en el carril destino de Lane: su proyeccion si va al lado, o el punto de entrada menos lo que le falta. */
	float MergeVirtualS(const ASplineRoad* Lane, bool& bOutAlongside) const;
	void FindMergeNeighbors(const ASplineRoad* Target, float SV, FMergeNeighbor& OutLead, FMergeNeighbor& OutLag) const;
	bool IsMergeGapAcceptable(const FMergeNeighbor& Lead, const FMergeNeighbor& Lag, float VCmps, float Urgency, bool bLagCooperating) const;
	void UpdateMerge(float DeltaTime);
	void OnMergeDone(const ASplineRoad* FromLane, const FMergeNeighbor& Lag, double Now);
	void TickMergeDiagnostics();
	/** Mientras busca hueco: quedarse detras del que va a su altura en el destino. */
	float ComputeMergeCapCmps() const;
	/** El que colabora: deja delante el hueco que le han pedido. */
	float ComputeMergeCoopCapCmps() const;

	bool bMergeGapOk = false;
	double MergeCheckSec = -1.0;
	double MergeWaitStartSec = -1.0;
	float MergeCapCmps = BIG_NUMBER;
	float MergeUrgency = 0.f;
	float MergeLeadGapCm = -1.f;
	float MergeLagGapCm = -1.f;
	/** Colaboracion pedida por un coche que se incorpora delante de mi. */
	mutable TWeakObjectPtr<ATrafficCar> MergeCoopFor;
	double MergeCoopUntil = -1.0;
	double MergeCoopStartSec = -1.0;
	mutable double MergeCoopBlockUntil = -1.0;
	float MergeCoopGapCm = 0.f;
	float MergeCoopSpeedCmps = 0.f;
	/** Diagnostico: frenada que provoca al de detras al entrar. */
	TWeakObjectPtr<ATrafficCar> MergeCutLag;
	double MergeCutT0 = -1.0;
	double MergeCutPrevT = -1.0;
	float MergeCutPrevV = 0.f;
	float MergeCutMaxDecel = 0.f;
	FString MergeCutLane;
	TWeakObjectPtr<ATrafficCar> LastHitCar;
	double LastHitSec = -10.0;
	double LastWorldHitSec = -10.0;
	/** Contadores de la partida (traffic.Informe). */
	static int32 MergeCountTotal;
	static int32 MergeCutCount;
	static int32 CarHitCount;
	static int32 WorldHitCount;
	static double MergeWaitSum;
	static float MergeWaitMax;
	static FString MergeWaitMaxLane;
	static FString HitSummary;

	virtual void NotifyHit(class UPrimitiveComponent* MyComp, AActor* Other, class UPrimitiveComponent* OtherComp, bool bSelfMoved,
		FVector HitLocation, FVector HitNormal, FVector NormalImpulse, const FHitResult& Hit) override;

	UPROPERTY(EditAnywhere, Category="AI|Stop")
	float StopHaltCm = 150.f;

	UPROPERTY(VisibleAnywhere, Category="AI|Stop")
	bool bEndStopActive = false;

	// ===== Lane Change =====

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	bool bEnableLaneChange = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float IncentiveThreshold_ms = 1.3f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float UsefulGain_ms = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float T_Front = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float T_Back = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float T_Merge = 0.55f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float D_Min_cm = 550.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Normal")
	float Normal_T_Front = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Normal")
	float Normal_T_Back = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Normal")
	float Normal_T_Merge = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Normal")
	float Normal_D_Min_cm = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float AmaxBrake_cmps2 = 600.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float LaneChangeCooldownSec = 1.5f;

	UPROPERTY(EditAnywhere, Category="Traffic|LaneChange")
	float MinDistBetweenChangesCm = 3000.f;

	UPROPERTY(EditAnywhere, Category="Traffic|LaneChange")
	float KappaMax = 0.22f;

	float LastLaneChangeWorldTime = -BIG_NUMBER;
	float LastLaneChangeS = -BIG_NUMBER;
	float GetHalfVehicleLengthCm() const { return VehicleLengthCm * 0.5f; }

	/** Lo que sobresale el remolque por detras del camion (cm); 0 sin remolque. Lo escribe UTrafficTrailerComponent. */
	UPROPERTY(Transient, VisibleAnywhere, Category="Traffic|Trailer")
	float TrailerRearExtraCm = 0.f;

	TWeakObjectPtr<class UTrafficTrailerComponent> TrailerComponent;

	/** Del centro del vehiculo a su parte trasera, con el remolque. */
	float GetRearHalfLengthCm() const { return VehicleLengthCm * 0.5f + TrailerRearExtraCm; }

	UPROPERTY(VisibleAnywhere, Category="Traffic|LaneChange")
	ELaneChangeState LaneChangeState = ELaneChangeState::None;

	UPROPERTY(VisibleAnywhere, Category="Traffic|LaneChange")
	float LaneChangeCooldown = 0.f;

	UPROPERTY(VisibleAnywhere, Category="Traffic|LaneChange")
	float LaneChangeEvalTimer = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float LaneChangeDuration = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float ForcedMergeLaneChangeDuration = 0.25f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange",
		meta=(ClampMin="0.5", ToolTip="Aceleracion lateral maxima (m/s^2) del cambio de carril. La duracion se alarga lo necesario para no superarla segun la distancia real entre carriles. LaneChangeDuration es solo el minimo."))
	float LaneChangeMaxLateralAccelMs2 = 2.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange",
		meta=(ClampMin="3", ClampMax="45", ToolTip="Angulo maximo (grados) entre el coche y el carril durante un cambio de carril normal. A poca velocidad alarga la maniobra."))
	float LaneChangeMaxHeadingDeg = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange",
		meta=(ClampMin="0.5", ToolTip="Duracion maxima (s) de un cambio de carril normal (no por obstaculo)."))
	float LaneChangeMaxDurationSec = 5.f;

	/** Duracion calculada para el cambio de carril en curso (s). */
	UPROPERTY(VisibleInstanceOnly, Category="Traffic|LaneChange")
	float ActiveLaneChangeDurationSec = 0.75f;

	/** Duracion del cambio de carril segun velocidad, distancia lateral y limites de confort. */
	float ComputeLaneChangeDurationSec(const ASplineRoad* TargetLane, bool bForcedMerge, bool bObstacle) const;

	UPROPERTY()
	ASplineRoad* PendingTargetLane = nullptr;

	float PendingTargetS = -1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return")
	float ReturnToPreferredLaneMinTimeSec = 2.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return")
	float ReturnToPreferredLaneMinDistanceCm = 1800.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|LaneChange|Return")
	float CurrentLaneEnterTime = -BIG_NUMBER;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|LaneChange|Return")
	float CurrentLaneEnterS = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return", meta=(ClampMin="0.0", ClampMax="1.0"))
	float LongLeftLaneCruiseChance = 0.12f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|LaneChange|Return")
	bool bAllowLongLeftLaneCruise = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return")
	float ForceReturnToPreferredLaneAfterSec = 8.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return")
	float ForceReturnToPreferredLaneAfterDistanceCm = 6500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange|Return")
	float ForcedReturnAllowedNegativeGain_ms = 3.0f;

	// ===== IDM =====

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_DesiredTimeHeadwaySec = 1.4f;

	/** Tiempo de seguimiento maximo (s) en vias urbanas (limite <= IDM_UrbanSpeedLimitKmh). En ciudad y en las colas
	 *  los conductores van a 1-1,5 s; con los 2 s de carretera las colas avanzan despacio y una glorieta de un carril
	 *  daba la mitad de su capacidad. Entre el limite urbano y +30 km/h se pasa gradualmente al valor de arriba. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_UrbanTimeHeadwaySec = 1.3f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_UrbanSpeedLimitKmh = 50.f;

	/** Tiempo de seguimiento (s) en carretera y autovia (limite >= IDM_UrbanSpeedLimitKmh + 30), en lugar de
	 *  IDM_DesiredTimeHeadwaySec si es > 0. Medio real en autovia ~1,5 s (capacidad ~2000 veh/h por carril); los BP
	 *  traen 2,1 s, con los que cualquier coche a menos de ~60 m "frenaba" al de detras y el MOBIL cambiaba de
	 *  carril por nada. Cada conductor lo escala con su factor de prudencia. 0 = usar IDM_DesiredTimeHeadwaySec. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM", meta=(ClampMin="0"))
	float IDM_RoadTimeHeadwaySec = 1.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_MinGapCm = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_MaxAccelCmps2 = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_ComfortableDecelCmps2 = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_AccelerationExponent = 4.f;

	/** Horizonte (s) al que se evalua el IDM cuando pide acelerar (control P de pedales). A un tick vista el
	 *  objetivo era v + a*dt ~ v y el acelerador lo ponia solo el margen HeadroomKmh (0,5 km/h en glorietas). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|IDM")
	float IDM_AccelHorizonSec = 0.6f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|DriverProfile")
	float DriverHeadwayFactor = 1.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|DriverProfile")
	float DriverLaneChangeAggression = 1.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|DriverProfile")
	float DriverCooperationFactor = 1.0f;

	/**
	 * Perfiles de conductor posibles para este vehiculo. Al activarse se elige uno segun
	 * su SelectionWeight. Vacio = comportamiento por defecto (sin variacion).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|DriverProfile")
	TArray<TObjectPtr<class UTrafficDriverProfile>> DriverProfiles;

	/** Perfil elegido en la ultima activacion (nullptr si no hay perfiles). */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category="Traffic|DriverProfile")
	TObjectPtr<class UTrafficDriverProfile> ActiveDriverProfile = nullptr;

	/** Aplica un perfil concreto (sortea sus factores). nullptr = valores base del vehiculo. */
	UFUNCTION(BlueprintCallable, Category="Traffic|DriverProfile")
	void ApplyDriverProfile(class UTrafficDriverProfile* Profile);

	/** Sortea un conductor de la poblacion por defecto (UTrafficSettings, "Driver Population"). */
	void ApplyPopulationDriver();

	/** Factor sobre el hueco critico de ceda, stop y glorieta (1 = referencia HCM). */
	float GetDriverGapFactor() const { return DriverRolled.CriticalGap; }
	/** Velocidad deseada respecto al limite del carril. */
	float GetDriverSpeedVsLimit() const { return DriverRolled.SpeedVsLimit; }
	/** Factor de la aceleracion lateral que tolera en curvas y giros. */
	float GetDriverCurveLatFactor() const { return DriverRolled.CurveLatAccel; }
	/** Tiempo de reaccion al arrancar (s, 0 = sin retraso). */
	float GetDriverStartReactionSec() const { return DriverRolled.StartReactionSec; }
	/** Decision del conductor sorteada (N(0,1); >0 decidido, <0 prudente; 0 sin poblacion). */
	float GetDriverDecisiveness() const { return DriverRolled.Decisiveness; }

	static float ComputeLookTimeFromSpeedKmh(float SpeedKmh, float MinLookTime, float MaxLookTime);
	static bool IsLaneChangeCooldownSatisfied(float NowSeconds, float LastLaneChangeWorldTime, float LaneChangeCooldownSec, float CurrentS, float LastLaneChangeS, float MinDistBetweenChangesCm);
	/** T del IDM segun el limite del carril: IDM_UrbanTimeHeadwaySec en ciudad, IDM_DesiredTimeHeadwaySec en carretera. */
	float GetUrbanAdjustedTimeHeadwaySec(float LaneLimitKmh) const;

	static float ComputeIDMNextSpeedCmps(float CurrentSpeedCmps, float DesiredFreeSpeedCmps, float GapCm, float ClosingSpeedCmps, float DeltaTime, float DesiredTimeHeadwaySec, float MinGapCm, float MaxAccelCmps2, float ComfortableDecelCmps2, float AccelerationExponent);

	// ===== Road transition =====

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	bool bEnableNextRoadTransition = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float NextRoadTransitionTriggerCm = 120.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	bool bRandomizeNextRoad = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	bool bDebugNextRoadTransition = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|RoadTransition")
	float LastRoadTransitionTime = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float RoadTransitionGraceSec = 0.55f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|RoadTransition")
	bool bInRoadTransitionGrace = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float RoadTransitionSettleSec = 0.25f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|RoadTransition")
	float RoadTransitionGraceStartTime = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float TransitionMinFrontGapCm = 1100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float TransitionBlockedBrakeStrength = 0.85f;

	// ===== Intersection =====
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	EIntersectionTurnType PlannedIntersectionTurn = EIntersectionTurnType::Unknown;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	ASplineRoad* PlannedNextRoad = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bEnableIntersectionYield = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionYieldBiasSec = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionMinApproachSpeedKmh = 6.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionCreepSpeedKmh = 5.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionPreviewOnNextRoadCm = 1100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionSteerPreviewCm = 1800.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionEntryBlockDistanceCm = 1300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionPathConflictDistanceCm = 360.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionReservationHoldSec = 1.60f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionReservationAcquireCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bDebugIntersectionLogic = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	bool bOwnsIntersectionReservation = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	float IntersectionReservationAcquireTime = -BIG_NUMBER;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	EIntersectionDriveState IntersectionDriveState = EIntersectionDriveState::None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	ATrafficIntersectionController* ActiveIntersectionController = nullptr;


	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	ASplineRoad* DesiredExitRoad = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	bool bHasActiveIntersectionOccupancy = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionExitReleaseCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionYieldApproachStartCm = 1400.f; //1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionYieldApproachSpeedKmh = 8.f; //10.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionEnterSpeedKmh = 9.f; //12.f;

	/** Giros en cruces: aceleracion lateral comoda (cm/s2) sobre el radio minimo del recorrido interior. Velocidad de
	 *  giro = sqrt(a * R) (entre 8 y 30 km/h); se frena hacia ella desde el acceso y se mantiene hasta alinearse con
	 *  el carril de salida. Antes un giro a la izquierda llegaba a 30-36 km/h, se abria 3 m y chocaba con el coche
	 *  parado en el ceda del otro carril. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionTurnLateralAccelCmps2 = 250.f;

	/** Velocidad de giro del cruce en curso (cm/s) y carril de salida al que se aplica. */
	float IntersectionTurnCapCmps = BIG_NUMBER;
	TWeakObjectPtr<const ASplineRoad> IntersectionTurnLane;
	/** Acceso por el que entro al cruce en curso (el recorrido interior va de aqui a IntersectionTurnLane). */
	TWeakObjectPtr<const ASplineRoad> IntersectionTurnFromLane;

	/** Cruzando: ya en el carril de salida (se cambia en la linea de parada) sin haber recorrido aun el tramo interior.
	 *  Mientras dura, direccion y sensor siguen el recorrido interior y no el carril de salida. */
	bool IsIntersectionTurnActive() const;
	/** Tipo de giro de un carril a otro (para intermitentes y diagnostico). */
	EIntersectionTurnType GetTurnTypeBetween(const ASplineRoad* FromRoad, const ASplineRoad* ToRoad) const { return ComputeTurnTypeToRoad(FromRoad, ToRoad); }
	/** Punto del recorrido interior mas cercano al coche y su tangente. */
	bool GetIntersectionPathFrame(FVector& OutClosest, FVector& OutTangent) const;

	/** Velocidad de giro (cm/s) del recorrido de SplineActor a ExitRoad en el cruce activo, o BIG_NUMBER si va recto. */
	float GetIntersectionTurnSpeedCmps(const ASplineRoad* ExitRoad) const;
	/** Limite por el giro: perfil de frenada en el acceso y tope durante el giro ya en el carril de salida. */
	float ComputeIntersectionTurnSpeed_Cmps() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	bool bDisableLaneChangeOnIntersectionApproach = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionLaneChangeBlockCm = 3000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionHardStopToleranceCm = 14.f; //40.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Intersection")
	bool bIntersectionRouteLocked = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionPathSampleStepCm = 80.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionEntrySampleBackCm = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionExitSampleForwardCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionRightTurnApexBiasCm = 120.f; //220.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionLeftTurnApexBiasCm = 300.f; // 420.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Intersection")
	float IntersectionPathLookAheadCm = 200.f; //350.f;

	float GetDistanceToIntersection() const;
	float GetETAtoIntersection() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	bool bEnableReturnToPreferredLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float ReturnGainThreshold_ms = 0.2f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float ReturnHeadwayFactor = 1.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	bool bPreferOuterLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float NormalLaneEvalMinSec = 0.01f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float NormalLaneEvalMaxSec = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float ForcedMergeEvalMinSec = 0.001f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float ForcedMergeEvalMaxSec = 0.005f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|LaneChange")
	float NormalExtraUsefulGain_ms = 0.20f;

	// ===== Dynamic Obstacles =====
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	bool bReactToRoadObstacles = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleLookAheadCm = 5000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleAvoidanceStartCm = 5000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	float ObstacleComfortableDecelCmps2 = 180.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleHardBrakeDistanceCm = 250.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleStopGapCm = 70.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleAvoidanceEvalMinSec = 0.01f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleAvoidanceEvalMaxSec = 0.1f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	float ObstacleCreepSpeedKmh = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	bool bDebugObstacleAvoidance = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles")
	bool bHasObstacleAhead = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles")
	float DistanceToObstacleCm = BIG_NUMBER;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles")
	float DistanceToObstacleStopCm = BIG_NUMBER;

	// Resultado cacheado de FindObstacleAhead/FindLaneClosureAhead/TryGetQueuedObstacleFromLeader,
	// refrescado cada ObstacleLogicIntervalSec en vez de cada tick (son consultas caras de spline/overlap).
	// La reaccion (frenar, intentar cambiar de carril, metricas) se sigue evaluando cada tick, solo la
	// deteccion en si esta escalonada.
	bool bCachedAnyObstacleAhead = false;
	float CachedObstacleAheadDistCm = BIG_NUMBER;
	float CachedObstacleAheadStopDistCm = BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles")
	bool bForceAvoidBrokenVehicles = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle")
	float ObstacleUrgencyDistanceCm = 1400.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles|Avoidance")
	bool bMandatoryObstacleAvoidance = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Avoidance")
	float ObstacleMandatoryAvoidanceDistanceCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Avoidance")
	float ObstacleCriticalAvoidanceDistanceCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Avoidance")
	float ObstacleRetryIntervalSec = 0.02f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstacleQueueSpacingCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstaclePriorityHoldSec = 1.25f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstacleMaxQueueBypassWaitSec = 3.5f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacle|Queue")
	float ObstacleAvoidanceFirstSeenTime = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	int32 ObstacleMaxActiveQueueIndex = 1;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstacleQueueCreepSpeedKmh = 4.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstacleQueueMaxLookBehindCm = 3500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacle|Queue")
	float ObstacleQueueBypassAfterSec = 3.5f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacle|Queue")
	int32 ObstacleQueueIndex = INDEX_NONE;

	// ===== Obstacle lane-change flow =====
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstacleGhostLeaderActivationAlpha = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstacleMergeLaunchTargetKmh = 12.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstacleMergeLaunchHoldSec = 0.75f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstacleMergeLaunchThrottle = 0.32f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstaclePostTransitionSpeedCapKmh = 18.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Obstacles|Flow")
	float ObstaclePostTransitionHoldSec = 0.25f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles|Flow")
	bool bCurrentLaneChangeByObstacle = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Obstacles|Flow")
	float ObstacleLaunchUntil = -BIG_NUMBER;

	bool FindObstacleAheadOnLane(const ASplineRoad* Lane, float CurrentS, float LookAheadCm, float& OutDistanceCm, float& OutStopDistanceCm) const;
	bool IsPendingLaneBlockedByObstacle(float& OutDistanceCm) const;
	void AbortLaneChangeToPreviousLane();
	
	// ===== Pool =====

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	bool bUsePooling = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	bool bAutoActivateOnBeginPlay = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Pool")
	bool bPoolActive = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Pool")
	bool bRegisteredInVehicleList = false;

	float SpawnGraceTime = 2.0f;
	float SpawnTime = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	float PoolSpawnZOffsetCm = 20.f;

	// ===== Merge 2 -> 1 =====

	UPROPERTY(VisibleAnywhere, Category="Traffic|Merge")
	bool bMergeReservationGranted = false;

	UPROPERTY(VisibleAnywhere, Category="Traffic|Merge")
	float ReservedMergeTargetS = -1.f;

	UPROPERTY(VisibleAnywhere, Category="Traffic|Merge")
	TWeakObjectPtr<ATrafficCar> MergeConflictCar = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergeYieldBrakeStrength = 0.22f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergeYieldHeadwaySec = 1.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge")
	float MergePriorityBiasSec = 0.25f;

	// Reserva fuerte opcional para robustecer el merge
	UPROPERTY(VisibleAnywhere, Category="Traffic|Merge")
	bool bOwnsMergeSlot = false;

	UPROPERTY(VisibleAnywhere, Category="Traffic|Merge")
	float MergeSlotAcquireTime = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge|Cooperation")
	bool bEnableCooperativeMerge = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge|Cooperation")
	float CooperativeMergeLookAheadCm = 3200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge|Cooperation")
	float CooperativeMergeSpeedFactor = 0.76f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge|Cooperation")
	float CooperativeExtraHeadwaySec = 0.80f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Merge|Cooperation")
	float CooperativeMaxBrakeStrength = 0.14f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	bool bReduceSpawnOnForcedMergeLane = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	float ForcedMergeLaneSpawnMultiplier = 1.60f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Spawn|Merge")
	float ForcedMergeLaneExtraReservationSec = 0.60f;

	UPROPERTY()
	TWeakObjectPtr<ATrafficCar> ForcedPostTransitionLeader = nullptr;

	UPROPERTY()
	float ForcedPostTransitionLeaderUntil = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float PostTransitionLeaderHoldSec = 1.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float PostTransitionLeaderSpeedMarginKmh = 2.0f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout")
	ERoundaboutDriveState RoundaboutDriveState = ERoundaboutDriveState::None;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout")
	ATrafficRoundaboutController* ActiveRoundaboutController = nullptr;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout")
	ASplineRoad* DesiredRoundaboutExitRoad = nullptr;

	/** Plan de glorieta: a menos de RoundaboutPlanAheadCm de una glorieta el coche elige ya la salida y el carril de
	 *  acceso que le toca (DGT: derecho para la primera salida, izquierdos para las lejanas). En las bifurcaciones
	 *  coge la rama que lleva a ese carril y, si va por uno paralelo, se cambia si hay hueco. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Plan")
	bool bRoundaboutLanePlanning = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout|Plan")
	float RoundaboutPlanAheadCm = 40000.f;

	UPROPERTY(Transient, VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout|Plan")
	ATrafficRoundaboutController* RbPlanCtrl = nullptr;

	UPROPERTY(Transient, VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout|Plan")
	ASplineRoad* RbPlanExit = nullptr;

	/** Carril de acceso previsto (0 = el derecho, que va al anillo exterior) y puesto de la salida (0 = la primera). */
	UPROPERTY(Transient, VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout|Plan")
	int32 RbPlanLane = -1;

	UPROPERTY(Transient, VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout|Plan")
	int32 RbPlanRank = -1;

	const ASplineRoad* RbPlanCheckedRoad = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutApproachSpeedKmh = 8.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEnterSpeedKmh = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutCirculationSpeedKmh = 14.f;

	/** Velocidad maxima al cruzar la linea de ceda de una glorieta y al incorporarse al anillo (km/h), aunque
	 *  este vacia: la entrada obliga a desviarse (glorieta de un carril, R~20 m: 20-30 km/h). Se llega a ella
	 *  frenando con ComfortableDecelCmps2. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout", meta=(ClampMin="5"))
	float RoundaboutEntryMaxSpeedKmh = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitLookAheadCm = 300.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitQueueStartCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitStopBeforeCm = 220.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitBlockedBrakeStrength = 0.95f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitPhysicalToleranceCm = 260.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEntryCommitFrontGapCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEntryCommitBackGapCm = 550.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitCommitFrontGapCm = 650.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitCommitBackGapCm = 150.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEnterHoldSec = 0.85f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutEnterBlendDistanceCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitSteerStartCm = 1200.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutExitSteerPreviewCm = 900.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Roundabout")
	float RoundaboutBlockedExitSpeedFactor = 0.75f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout")
	float RoundaboutEntryStartSOnRing = -1.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Roundabout")
	float RoundaboutEntryStartTime = -BIG_NUMBER;

	// ===== Intersection helpers expuestos al controller =====

	bool HasPriorityOver(const ATrafficCar* Other) const;
	bool PathsConflictAtIntersection(const ATrafficCar* Other) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float PostTransitionSpeedCapKmh = 6.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|RoadTransition")
	float PostTransitionSafetyHoldSec = 1.0f;

	UPROPERTY()
	float PostTransitionSafetyUntil = -BIG_NUMBER;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Emergency")
	ETrafficEmergencyState EmergencyState = ETrafficEmergencyState::None;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	bool bCanBreakDown = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float BreakdownDurationBeforePoliceSec = 8.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float RepairDurationSec = 5.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	bool bIsEmergencyVehicle = false;

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void TriggerBreakdown();

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void TriggerBreakdownCustom(bool bAutoResolve, float AutoResolveDelaySec);

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void ResolveBreakdown();

	UFUNCTION(BlueprintPure, Category="Traffic|Emergency")
	bool IsInIncident() const;

	UFUNCTION(BlueprintPure, Category="Traffic|Emergency")
	float GetCurrentSplineDistanceCm() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float BreakdownObstacleRadiusCm = 700.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float BreakdownStopBeforeObstacleCm = 900.f;

	void RegisterSelfAsObstacle();
	void UnregisterSelfAsObstacle();
	void CallPolice();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	UParticleSystem* BreakdownSmokeFX;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	UStaticMeshComponent* WarningTriangle;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	UMaterialInterface* BreakdownMaterial = nullptr;

	UPROPERTY()
	TArray<TObjectPtr<UMaterialInterface>> OriginalVehicleMaterials;

	UPROPERTY()
	bool bBreakdownMaterialApplied = false;

	FTimerHandle BreakdownResolveTimerHandle;

	void ApplyBreakdownVisuals();
	void ClearBreakdownVisuals();
	void ForceEmergencyStop();

	UFUNCTION(BlueprintPure, Category="Traffic|Emergency")
	bool CanBreakDownSafely() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float MinBreakdownDistanceFromLaneStartCm = 2500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float MinBreakdownDistanceFromLaneEndCm = 2000.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	bool bEmergencyCorridorActive = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencyPullAsideOffsetCm = 140.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencyVehicleCenterOffsetCm = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float NormalLaneCenterOffsetCm = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencyCorridorSpeedKmh = 12.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	ATrafficCar* EmergencyTargetCar = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	ASplineRoad* EmergencyTargetLane = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Emergency")
	float EmergencyTargetS = -1.f;

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void SetBrokenDown();

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void SetEmergencyCorridorActive(bool bActive);

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void ApplyEmergencyCorridorBehaviour(float DeltaTime);

	UFUNCTION(BlueprintCallable, Category="Traffic|Emergency")
	void SetEmergencyVehicleTarget(ATrafficCar* BrokenCar);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Debug")
	bool bDebugSpeedText = false;

	AActor* GetCurrentObstacleAhead(float& OutObstacleDistCm, float& OutObstacleStopDistCm) const;

	UPROPERTY()
	float StoredMaxSpeedKmhBeforeEmergency = 25.f;

	UPROPERTY()
	bool bStoredLaneChangeEnabledBeforeEmergency = true;

	float GetCurrentLaneSpeedLimitKmh() const;	

protected:
	virtual void BeginPlay() override;
	void FinalizeLaneChange();
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	UPROPERTY()
	UChaosVehicleMovementComponent* MoveComp = nullptr;

	// Jugador: velocidad del vehiculo copiado (doble), busqueda de carril y su cambio.
	FVector ProxyVelocity = FVector::ZeroVector;
	float PlayerLaneTimer = 0.f;
	bool bPlayerSetupDone = false;
	ASplineRoad* FindPlayerLane(const FVector& Loc, const FVector& Fwd, bool bAnyHeading) const;
	void SetPlayerLane(ASplineRoad* NewLane);
	/** Otros carriles que pisa la carroceria del jugador (a caballo, cruzado): tambien esta en sus listas, porque los
	 *  bloquea. Se buscan con las cuatro esquinas del coche. */
	TArray<ASplineRoad*> PlayerExtraLanes;
	float PlayerSecondTimer = 0.f;
	ASplineRoad* FindLaneUnderPoint(const FVector& P) const;
	void SetPlayerExtraLanes(const TArray<ASplineRoad*>& Lanes);

	// ================= Registro / caches por frame =================

	class UTrafficVehicleRegistrySubsystem* GetRegistry() const;

	/** Llamar cuando el coche empiece un cambio de carril o reciba una reserva de incorporacion. */
	void NotifyLaneActivity();

	struct FSplineSCacheEntry
	{
		const USplineComponent* Spline = nullptr;
		float S = 0.f;
	};

	// Ultimo punto (input key) de este coche en cada spline consultada: la siguiente consulta busca solo en los
	// segmentos de alrededor en vez de recorrer la spline entera (en carriles de km la busqueda completa costaba
	// ~73 us y se hacian ~550 por frame con 150 coches).
	struct FSplineKeyHint
	{
		const USplineComponent* Spline = nullptr;
		float Key = -1.f;
	};
	static constexpr int32 SplineKeyHintSize = 8;
	mutable FSplineKeyHint SplineKeyHints[SplineKeyHintSize];
	mutable int32 SplineKeyHintNext = 0;
	float FindSplineKeyHinted(const USplineComponent* Spline, const FVector& Location) const;

	static constexpr int32 SplineSCacheSize = 4;
	mutable FSplineSCacheEntry SplineSCache[SplineSCacheSize];
	mutable int32 SplineSCacheNum = 0;
	mutable uint64 SplineSCacheFrame = MAX_uint64;
	mutable FVector SplineSCacheLocation = FVector::ZeroVector;

	// ================= Perfil de conductor =================

	/** Valores del Blueprint antes de aplicar ningun perfil (los factores se aplican sobre estos). */
	struct FDriverBaseTunables
	{
		bool bCaptured = false;
		float IDM_MaxAccelCmps2 = 0.f;
		float IDM_ComfortableDecelCmps2 = 0.f;
		float Normal_T_Front = 0.f;
		float Normal_T_Back = 0.f;
		float Normal_T_Merge = 0.f;
		float LaneChangeDuration = 0.f;
		float LaneChangeCooldownSec = 0.f;
	};

	/** Factores sorteados del perfil activo (todos 1 sin perfil). */
	struct FDriverRolledFactors
	{
		float Speed = 1.f;
		float Headway = 1.f;
		float MaxAccel = 1.f;
		float ComfortDecel = 1.f;
		float LaneChangeGap = 1.f;
		float LaneChangeDuration = 1.f;
		float LaneChangeCooldown = 1.f;
		float SpeedVsLimit = 1.f;
		float CurveLatAccel = 1.f;
		float CriticalGap = 1.f;
		float StartReactionSec = 0.f;
		float Decisiveness = 0.f;
	};

	FDriverBaseTunables DriverBase;
	FDriverRolledFactors DriverRolled;
	float AppliedDriverSpeedFactor = 1.f;
	bool bDriverFactorsApplied = false;
	/** Conductor sorteado de la poblacion por defecto (sin data asset). */
	bool bPopulationDriver = false;

	// Tiempo de reaccion al arrancar: desde cuando esta parado con el objetivo a cero y cuando se le deja arrancar.
	float StartHeldSinceSec = -1.f;
	float StartGoAtSec = -1.f;
	bool bStartPrevLeaderBlocking = false;
	bool bStartPrevWaitingAtLine = false;
	/** Retrasa el arranque desde parado el tiempo de reaccion del conductor: desde que el de delante se pone en marcha
	 *  (cola) o desde que llega el permiso en la linea (bWaitingAtLine pasa a false). Devuelve el objetivo a aplicar. */
	float ApplyStartReactionDelay(float DesiredCmps, float CurrentCmps, bool bWaitingAtLine);

	void CaptureDriverBaseTunables();

	/**
	 * Reaplica DriverRolled sobre los valores base. Idempotente: se puede llamar despues de
	 * ApplySpawnSpeedProfile / ApplyRoadSpeedProfile, que reescriben velocidad y frenada.
	 */
	void ApplyDriverFactors();

	// ================= LOD cinematico =================

	bool bKinematicLOD = false;
	float KinematicSpeedCmps = 0.f;

	// Inputs filtrados con las mismas tasas de subida/bajada que usa Chaos.
	float KinematicThrottle = 0.f;
	float KinematicBrake = 0.f;
	float KinematicSteer = 0.f;
	float KinematicWheelbaseCm = 270.f;
	float KinematicMaxSteerDeg = 40.f;
	bool bKinematicGeometryInitialized = false;

	FVector KinematicGroundPoint = FVector::ZeroVector;
	FVector KinematicGroundNormal = FVector::UpVector;
	bool bKinematicHasGround = false;
	float KinematicGroundTraceTimer = 0.f;

	/** Altura del origen del actor sobre el suelo, medida cuando el coche va con fisica. */
	float KinematicRideHeightCm = 0.f;
	bool bKinematicRideHeightMeasured = false;
	float RideHeightMeasureTimer = 0.f;

	/** Momento del primer intento fallido de volver a fisica (solapado con otro coche); <0 si no hay. */
	double KinematicExitBlockedSinceSec = -1.0;
	double LastPhysicsResumeSec = -1.0;

	/** Componentes que generaban eventos de solape antes de pasar a modo simple (se les devuelven al volver a fisica). */
	TArray<TWeakObjectPtr<UPrimitiveComponent>> KinematicOverlapComps;
	void SetFarOverlapEvents(bool bFar);

	/** Luz de emergencia (componentes "EmerencySphere" y "EmergencyLight" del Blueprint): se aplica solo cuando cambia el
	 *  estado, en lugar del Event Tick de cada Blueprint de coche. 255 = aun sin aplicar. */
	uint8 AppliedEmergencyVisualState = 255;
	TWeakObjectPtr<USceneComponent> EmergencySphereComp;
	TWeakObjectPtr<USceneComponent> EmergencyLightComp;
	void UpdateEmergencyVisuals();

	// Estado del controlador de pedales
	float PedalIntegralCmps2 = 0.f;
	float LastPedalCmd = 0.f;          // >0 acelerador, <0 freno
	uint64 LastPedalCmdFrame = 0;

	/** Convierte la velocidad objetivo en acelerador/freno (bUseFeedforwardPedalController). */
	void ApplyFeedforwardPedals(float TargetCmps, float CurrentCmps, float DeltaTime);

	/** true si la caja del coche se solapa con otro ATrafficCar (para no volver a fisica dentro de el). */
	bool IsOverlappingOtherTrafficCar() const;

	void InitKinematicGeometry();
	void TickKinematicMotion(float DeltaTime);
	bool TraceKinematicGround(const FVector& AtLocation, FVector& OutPoint, FVector& OutNormal, bool bAllowProfile = true) const;
	/** Altura del suelo segun el perfil precalculado del carril (traffic.LOD.SueloPerfil). false: hay que trazar. */
	bool SampleLaneGroundProfile(const FVector& AtLocation, FVector& OutPoint, FVector& OutNormal) const;
	void MeasureRideHeightIfGrounded(float DeltaTime);

	// ================= Performance / Tick splitting =================

	UPROPERTY(EditAnywhere, Category="Traffic|Performance")
	bool bUseSplitTickLogic = true;

	UPROPERTY(EditAnywhere, Category="Traffic|Performance", meta=(ClampMin="0.02", ClampMax="1.0"))
	float SlowLogicIntervalSec = 0.15f;

	UPROPERTY(EditAnywhere, Category="Traffic|Performance", meta=(ClampMin="0.02", ClampMax="1.0"))
	float ObstacleLogicIntervalSec = 0.12f;

	UPROPERTY(EditAnywhere, Category="Traffic|Performance", meta=(ClampMin="0.02", ClampMax="1.0"))
	float IntersectionLogicIntervalSec = 0.12f;

	UPROPERTY(EditAnywhere, Category="Traffic|Performance", meta=(ClampMin="0.05", ClampMax="2.0"))
	float MetricsLogicIntervalSec = 0.25f;

	float SlowLogicTimer = 0.f;
	float ObstacleLogicTimer = 0.f;
	float IntersectionLogicTimer = 0.f;
	float MetricsLogicTimer = 0.f;

	void UpdateSlowObstacleLogic(float DeltaTime);
	void UpdateSlowIntersectionAndRoundaboutLogic(float DeltaTime);
	void UpdateSlowMetricsLogic(float DeltaTime);

	UPROPERTY()
	ASplineRoad* PreviousSpline = nullptr;

	UPROPERTY()
	float LaneChangeProgress = 1.0f;

	UPROPERTY()
	float LaneChangeStartTime = 0.f;

	// ================= Helpers internos =================

	float ComputeSafeSpeed_Cmps(const ASplineRoad* SplineRoad) const;
	float ComputeFollowSpeed_Cmps(const ASplineRoad* SplineRoad, float& SafeSpeed) const;
	float ComputeEndOfLaneSpeed_Cmps(const ASplineRoad* SplineRoad) const;
	float GetDistanceAlongSplineCm(const USplineComponent* Spline, const FVector& World) const;
	float GetVehicleSpeed_Cmps(const ATrafficCar* Car) const;

	bool GetLeaderGapAndDv(const USplineComponent* Spline, const ATrafficCar* Leader,
		float& OutGapCm, float& OutDvCmps, float& OutVmeCmps, float& OutVleadCmps) const;

	bool IsLeaderUsable(const USplineComponent* Spline, const ATrafficCar* Leader, float& OutGapCm) const;

	static float KmhToCmps(float kmh) { return kmh * 27.777777f; }
	static float CmpsToKmh(float cmps) { return cmps * 0.036f; }

	// ===== Lane change helpers =====

	bool ShouldConsiderLaneChange() const;

	bool IsSafeAndUseful(const class ASplineRoad* TargetLane,
		float& OutGain_ms,
		float& OutS_Target,
		bool* OutSafeFront = nullptr,
		bool* OutSafeBack = nullptr,
		bool* OutBackComfortOK = nullptr,
		float* Out_tF = nullptr,
		float* Out_tB = nullptr) const;

	float EstimateTargetOnLane(const class ASplineRoad* TargetLane, float S_Target) const;
	/** bGapChecked: el hueco ya lo ha aceptado la incorporacion (UpdateMerge): no se vuelve a pedir el de un adelantamiento. */
	bool CommitLaneChange(class ASplineRoad* TargetLane, float S_Target, bool bGapChecked = false);

	float ComputeIDMTargetSpeed_Cmps(const ASplineRoad* SplineRoad, float SafeSpeedCmps, float DeltaTime) const;

	UPROPERTY()
	ASplineRoad* PendingNextRoad = nullptr;

	bool bRoadTransitionInProgress = false;

	const ASplineRoad* ChooseNextRoad() const;
	bool TryTransitionToNextRoad();
	void CommitRoadTransition(ASplineRoad* TargetRoad, float EntryS);
	bool CommitRoadTransitionExplicitS(ASplineRoad* TargetRoad, float EntryS);
	bool HasUsableNextRoad() const;
	bool ShouldReturnToPreferredLane(ASplineRoad*& OutPreferredLane) const;
	bool ShouldForceReturnToPreferredLane() const;

	UPROPERTY()
	ASplineRoad* PreferredCruiseLane = nullptr;

	UPROPERTY()
	TWeakObjectPtr<ATrafficPoolManager> PoolOwner;

	void ApplySpawnSpeedProfile();
	void SetVehiclePhysicsSleepingState(bool bSleeping);
	bool bReturnToPoolRequested = false;

	// ===== Merge helpers =====

	bool IsApproachingForcedMerge(float& OutDistToEnd, ASplineRoad*& OutTargetLane) const;
	bool ShouldYieldAtMerge(ASplineRoad* TargetLane, float& OutTargetS, ATrafficCar*& OutBlockingCar) const;
	bool IsLaneChangeCandidateAllowed(const ASplineRoad* Candidate) const;
	/** El carril pasa ahora mismo junto al coche (un vecino puede no llegar a toda la longitud del carril propio). */
	bool IsLaneAlongside(const ASplineRoad* Lane) const;
	/** Distancia lateral maxima al carril destino para poder cambiarse a el. */
	static constexpr float LaneChangeMaxLateralCm = 700.f;

	// ===== Autovia (TrafficCar_Highway.cpp) =====
	void UpdateHighwayLaneChange(float DeltaTime);
	/** MOBIL hacia un carril adyacente. Devuelve false si no se puede evaluar (alguien en paralelo, carril sin datos).
	 *  OutIncentiveCmps2 > 0 = compensa cambiar (ya incluye umbral y sesgo a la derecha). */
	bool EvaluateHighwayLaneChange(const ASplineRoad* Target, float& OutIncentiveCmps2, bool& bOutSafe, bool* bOutCanSignal = nullptr) const;
	/** Aceleracion IDM (cm/s^2) de ESTE conductor a velocidad V con un lider a GapCm (BIG_NUMBER = libre). */
	float HighwayIdmAccelCmps2(float VCmps, float GapCm, float LeaderVCmps, float LaneLimitKmh) const;
	/** Tope de velocidad por los carriles vecinos (BIG_NUMBER = sin tope): no adelantar por la derecha al del carril
	 *  izquierdo y dejar hueco a quien senaliza hacia mi carril. */
	float ComputeHighwayNeighborCapCmps() const;
	bool IsHighwayLaneAllowed(const ASplineRoad* Lane) const;
	const ASplineRoad* FindMergeFeederInto(const ASplineRoad* Lane) const;
	bool HasMergingCarAlongside(const ASplineRoad* Feeder) const;
	float ComputeHighwayTargetS(const ASplineRoad* Target) const;
	float HighwayFrontGapNeededCm(float VCmps, float FrontVCmps) const;
	float HighwayBackGapNeededCm(float VCmps, float BackVCmps) const;
	/** Autovia: en el carril de aceleracion, seguir acelerando antes de buscar hueco si aun va lento y queda carril. */
	bool ShouldDelayHighwayMerge(const ASplineRoad* Target, float DistToEndCm) const;
	/** Autovia: esperando hueco en el carril de aceleracion, velocidad para meterse detras del de al lado. */
	float ComputeHighwayMergeCapCmps() const;
	bool IsHighwayMergeLane() const;

	ASplineRoad* HighwayIntentLane = nullptr;
	float HighwayIntentStartSec = -1.f;
	float HighwayIntentLeadSec = 2.f;
	float HighwayEvalTimer = 0.f;
	float HighwayLastCancelSec = -BIG_NUMBER;
	float HighwayLastCommitTrySec = -BIG_NUMBER;
	/** Glorieta de varios carriles: ultimo intento de pasar del carril interior al exterior. */
	float RingTransferLastTrySec = -BIG_NUMBER;
	/** Paso del carril interior al exterior antes de la salida deseada (true si se ha pasado). */
	bool TryRoundaboutRingTransfer();

	/** Registro de glorietas: por que un coche se pasa su salida (o su traspaso al exterior) y da otra vuelta. */
	struct FRoundaboutPassLog
	{
		const ASplineRoad* Ring = nullptr;
		const ASplineRoad* Exit = nullptr;
		float PrevDist = -1.f;
		float MaxStep = 0.f;
		// Salida (anillo exterior)
		int32 WinFrames = 0;
		int32 FarFrames = 0;
		float MinWorldDist = BIG_NUMBER;
		int32 BlockedFrames = 0;
		float MinBlockGap = BIG_NUMBER;
		int32 NoResFrames = 0;
		int32 CommitFails = 0;
		// Traspaso (anillos interiores)
		int32 TrTries = 0;
		int32 TrOuterGap = 0;
		int32 TrMidGap = 0;
		int32 TrCommitFails = 0;
		int32 TrLaneChange = 0;
		float TrWinMin = 0.f;
		float TrWinMax = 0.f;
	};
	FRoundaboutPassLog RbxPass;
	const ASplineRoad* RbxLastRing = nullptr;
	bool bRbxTransferred = false;
	float RbxNoExitLogSec = -BIG_NUMBER;
	/** Cada fotograma en un anillo: detecta cambios de anillo que no son traspaso y coches sin salida elegida. */
	void RbxNoteRing();
	/** Lleva la distancia a la salida; si el coche se la pasa, escribe el motivo y reinicia los contadores. */
	void RbxTrackPass(const ASplineRoad* Ring, float DistToExit, float Len, bool bTransfer);
	void RbxResetPass() { RbxPass = FRoundaboutPassLog(); }
	/** Por donde entro al anillo actual (acceso o anillo interior), cuando, y a que distancia del anillo estaba. */
	const ASplineRoad* RbxEnteredFrom = nullptr;
	float RbxEnterSec = -1.f;
	float RbxEnterOffCm = 0.f;
	void RbxNoteEnter(const ASplineRoad* From);
	/** Ultimo coche por el que ha parado la regla "nunca dentro de otro" del modo cinematico. */
	TWeakObjectPtr<const ATrafficCar> KinematicNoseBlocker;
	/** Dando la orden de paso entre carriles del anillo (TryRoundaboutRingTransfer): CanCommitTransitionToRoad pide menos sitio delante. */
	bool bRbxRingTransferCommit = false;
	/** Traspaso entre anillos: intermitente puesto (hasta RbxSignalUntil) para pasarse al anillo RbxSignalRing. */
	float RbxSignalUntil = -1.f;
	const ASplineRoad* RbxSignalRing = nullptr;
	/** Coche de otro anillo con intermitente hacia el mio al que le estoy abriendo hueco (cortesia), si hay. */
	TWeakObjectPtr<const ATrafficCar> RbxYieldingTo;
	/** Tope de velocidad por cortesia con quien senaliza para pasarse a mi anillo (BIG_NUMBER si no hay). Actualiza RbxYieldingTo. */
	float RbxCourtesyCapCmps();
	mutable bool bHighwayLogNextEval = false;
	mutable const ASplineRoad* HighwayFeederCacheLane = nullptr;
	mutable const ASplineRoad* HighwayFeederCache = nullptr;
	bool IsNearAnyMergeZone(float DistanceCm) const;

	bool ShouldCooperateAtMerge(float& OutSpeedFactor, float& OutExtraHeadwaySec, float& OutBrakeStrength) const;

	void RandomizeDriverProfile();
	bool IsForcedMergeSpawnLane() const;

	ATrafficCar* ResolveEffectiveLeader() const;
	ATrafficCar* GetFrontCarOnLaneAtS(const ASplineRoad* Lane, float QueryS) const;
	float ComputeLaneChangeBlendAlpha() const;

	// Intersection helpers

	bool IsApproachingIntersection() const;
	void UpdatePlannedIntersectionRoute();
	EIntersectionTurnType ComputeTurnTypeToRoad(const ASplineRoad* FromRoad, const ASplineRoad* ToRoad) const;

	bool ShouldYieldAtIntersection() const;
	//bool HasPriorityOver(const ATrafficCar* Other) const;
	bool IsOtherOnMyRightAtIntersection(const ATrafficCar* Other) const;
	bool IsOppositeApproach(const ATrafficCar* Other) const;
	//bool PathsConflictAtIntersection(const ATrafficCar* Other) const;

	void GatherIntersectionCandidates(TArray<ATrafficCar*>& OutCars) const;

	float ComputeIntersectionAwareSafeSpeed_Cmps() const;
	bool IsTargetRoadEntryBlocked(const ASplineRoad* TargetRoad, float& OutGapCm) const;
	bool IsOtherInsideIntersectionConflictZone(const ATrafficCar* Other) const;
	bool TryAcquireIntersectionReservation();
	void ReleaseIntersectionReservation();

	void BuildPlannedIntersectionPathSamples(TArray<FVector>& OutPoints) const;
	bool DoPlannedPathsConflict(const ATrafficCar* Other) const;

	bool IsTargetLaneSegmentOccupied(const ASplineRoad* TargetLane, float TargetS, float HalfWindowCm) const;

	void UpdateIntersectionControllerBinding();
	void UpdateIntersectionState();
	bool ShouldStopForManagedIntersection() const;
	float ComputeManagedIntersectionTargetSpeed_Cmps() const;
	bool IsInIntersectionProtectionZone() const;

	UFUNCTION()
	void OnDetectionBoxBeginOverlap(
		UPrimitiveComponent* OverlappedComp,
		AActor* OtherActor,
		UPrimitiveComponent* OtherComp,
		int32 OtherBodyIndex,
		bool bFromSweep,
		const FHitResult& SweepResult
	);

	UFUNCTION()
	void OnDetectionBoxEndOverlap(
		UPrimitiveComponent* OverlappedComp,
		AActor* OtherActor,
		UPrimitiveComponent* OtherComp,
		int32 OtherBodyIndex
	);

	bool GetIntersectionPathLookPoint(FVector& OutLookPoint) const;

	bool CanCommitTransitionToRoad(ASplineRoad* TargetRoad, float TargetS, ATrafficCar*& OutFrontCar, float& OutFrontGapCm) const;

	// Roundabout
	void UpdateRoundaboutControllerBinding();
	void UpdateRoundaboutState();
	float ComputeRoundaboutTargetSpeed_Cmps() const;
	bool ShouldStopForRoundabout() const;
	void UpdatePlannedRoundaboutExit();
	/** Plan de glorieta al cambiar de carril/pieza (ver bRoundaboutLanePlanning). */
	void UpdateRoundaboutPlan();
	void ClearRoundaboutPlan();
	/** Mascara de carriles de acceso (bit k = carril k) de la glorieta del plan alcanzables desde Road siguiendo NextRoads. */
	uint32 GetRoundaboutPlanReachMask(const ASplineRoad* Road) const;
	/** Cambio de carril que pide el plan: OutLane (vecino al que pasarse) o bOutHold (ya va bien: no cambiarse por gusto). */
	bool GetRoundaboutPlanLaneChange(ASplineRoad*& OutLane, bool& bOutHold) const;

	bool GetRoundaboutDistanceToDesiredExit(float& OutDistToExitCm, float& OutExitS) const;
	bool IsDesiredRoundaboutExitBlocked(float& OutGapCm) const;

	// Dynamic obstacles
	bool FindObstacleAhead(float& OutDistanceCm, float& OutStopDistanceCm) const;
	bool TryGetQueuedObstacleFromLeader(float& OutDistanceCm, float& OutStopDistanceCm) const;
	float ComputeObstacleTargetSpeed_Cmps() const;
	bool TryAvoidObstacleByLaneChange(float DistanceToObstacleCm);
	bool IsObstacleAvoidanceAllowed() const;
	bool TryObstacleLaneCandidate(ASplineRoad* CandidateLane, float InDistanceToObstacleCm, float& OutTargetS);
	bool TryEvaluateObstacleInsertionAtS(ASplineRoad* CandidateLane, float CandidateS, float StuckAlpha, float& OutAdjustedTargetS);

	bool HasObstacleAvoidancePriority(float ObstacleDistCm) const;
	int32 GetObstacleQueueIndex(float ObstacleDistCm) const;
	bool CanAttemptObstacleLaneChange(float ObstacleDistCm) const;

	// Metrics
	FVector MetricsLastLocation = FVector::ZeroVector;
	bool bMetricsHasLastLocation = false;
	float MetricsLastSpeedKmh = 0.f;

	void UpdateTrafficMetrics(float DeltaTime);

	float LastLowTTCEventTime = -BIG_NUMBER;
	float LastMinDistanceEventTime = -BIG_NUMBER;
	float LastEmergencyBrakeEventTime = -BIG_NUMBER;
	float LastOverspeedEventTime = -BIG_NUMBER;
	float LastOverlapEventTime = -BIG_NUMBER;

	UPROPERTY(EditAnywhere, Category="Traffic|Metrics|Safety")
	float SafetyEventCooldownSec = 1.0f;

	void UpdateTrafficSafetyMetrics(float DeltaTime);
	bool FindLaneClosureAhead(float& OutDistanceToClosureCm, float& OutStopDistanceCm) const;

	float GetMaxObstacleInsertionAheadCm(float InDistanceToObstacleCm) const;
};