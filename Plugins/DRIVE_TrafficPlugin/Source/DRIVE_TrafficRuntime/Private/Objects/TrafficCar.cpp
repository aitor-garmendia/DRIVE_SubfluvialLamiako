// ATrafficCar -- Ciclo de vida, Tick, control longitudinal (IDM) y lateral (volante), lider.
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Objects/TrafficLog.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "HAL/IConsoleManager.h"
#include "Components/SkeletalMeshComponent.h"
CSV_DEFINE_CATEGORY(TrafficAI, true);
DEFINE_LOG_CATEGORY(LogTrafficCar);
#include "Kismet/KismetMathLibrary.h"
#include "Kismet/GameplayStatics.h"
#include "DrawDebugHelpers.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Objects/TrafficPoolManager.h"
#include "Components/TrafficIntersectionController.h"
#include "Components/TrafficRoundaboutController.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "Subsystems/TrafficMetricsSubsystem.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Subsystems/TrafficSettings.h"
#include "TrafficCarPrivate.h"

using namespace TrafficCarPrivate;

// Insights, Subfluvial 2026-12-05: la malla esqueletica (ruedas) de los coches con fisica se animaba aunque no se
// viera (AlwaysTickPoseAndRefreshBones), ~4 ms por fotograma con 26 coches. Solo es aspecto: la fisica de Chaos no
// depende de la pose. Se lee al empezar la partida.
static TAutoConsoleVariable<int32> CVarTrafficAnimOnlyVisible(
	TEXT("traffic.Coches.AnimSoloVisibles"), 1,
	TEXT("1: las ruedas de los coches solo se animan cuando se ven (OnlyTickPoseWhenRendered). 0: siempre, como el Blueprint."),
	ECVF_Default);


namespace
{
	// Volante "crudo" que hay que pedir para que, tras la curva de entrada de Chaos, se aplique Desired.
	float InvertSteeringInputCurve(const FVehicleInputRateConfig& Cfg, float Desired)
	{
		const float D = FMath::Clamp(Desired, -1.f, 1.f);
		switch (Cfg.InputCurveFunction)
		{
		case EInputFunctionType::LinearFunction:
			return D;
		case EInputFunctionType::SquaredFunction:
			return FMath::Sign(D) * FMath::Sqrt(FMath::Abs(D));
		default:
			break;
		}
		FVehicleInputRateConfig& C = const_cast<FVehicleInputRateConfig&>(Cfg);
		float Lo = 0.f, Hi = 1.f;
		for (int32 It = 0; It < 16; ++It)
		{
			const float Mid = 0.5f * (Lo + Hi);
			(C.CalcControlFunction(Mid) < FMath::Abs(D) ? Lo : Hi) = Mid;
		}
		return FMath::Sign(D) * 0.5f * (Lo + Hi);
	}
}

/**
 * @brief Constructor de la clase ATrafficCar
 * Se especifica que la clase usa Tick() desde el principio de la ejecución.
 */

ATrafficCar::ATrafficCar()
{
	PrimaryActorTick.bCanEverTick = true;
}

void ATrafficCar::BeginPlay()
{
	Super::BeginPlay();

	MoveComp = Cast<UChaosVehicleMovementComponent>(GetVehicleMovementComponent());
	DefaultMaxSpeedKmh = MaxSpeedKmh;

	// La IA nunca va marcha atras. Con bReverseAsBrake (por defecto en Chaos) cualquier pulsacion de freno engrana
	// la marcha atras y, ya parado, el freno actua como acelerador hacia atras: coches retrocediendo en los ceda.
	if (MoveComp)
	{
		MoveComp->bReverseAsBrake = false;
	}

	// Fisica realista (antes de que el pool desactive el coche).
	ApplyPhysicsTuning();
	// Golpes contra otros coches y barreras: se cuentan en traffic.Informe (NotifyHit).
	if (USkeletalMeshComponent* Body = GetMesh())
	{
		Body->SetNotifyRigidBodyCollision(true);
		if (CVarTrafficAnimOnlyVisible.GetValueOnGameThread() != 0)
		{
			Body->VisibilityBasedAnimTickOption = EVisibilityBasedAnimTickOption::OnlyTickPoseWhenRendered;
		}
	}
	MeasureVehicleLengthFromMesh();

	// Valores del Blueprint antes de que ningun perfil de conductor los escale.
	CaptureDriverBaseTunables();

	if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
	{
		Registry->RegisterCar(this);
	}

	InitKinematicGeometry();

	SlowLogicTimer = FMath::FRandRange(0.f, SlowLogicIntervalSec);
	ObstacleLogicTimer = FMath::FRandRange(0.f, ObstacleLogicIntervalSec);
	IntersectionLogicTimer = FMath::FRandRange(0.f, IntersectionLogicIntervalSec);
	MetricsLogicTimer = FMath::FRandRange(0.f, MetricsLogicIntervalSec);

	if (!bUsePooling || bAutoActivateOnBeginPlay)
	{
		ApplySpawnSpeedProfile();
		RandomizeDriverProfile();
		RebindToNearestSplineFromCurrentLocation();
		bPoolActive = true;
		GatherVehicleData(EUpdateMode::Register);
	}
	else
	{
		bPoolActive = false;
		bRegisteredInVehicleList = false;
		SplineActor = nullptr;
		VehicleLeader = nullptr;
		bReturnToPoolRequested = false;

		SetActorTickEnabled(false);
		SetActorHiddenInGame(true);
		SetActorEnableCollision(false);

		if (MoveComp)
		{
			MoveComp->SetThrottleInput(0.f);
			MoveComp->SetBrakeInput(1.f);
			MoveComp->SetHandbrakeInput(true);
			MoveComp->SetSteeringInput(0.f);
			MoveComp->Deactivate();
			MoveComp->SetComponentTickEnabled(false);
		}

		SetVehiclePhysicsSleepingState(true);
	}
}

FVector ATrafficCar::GetVelocity() const
{
	if (ControlMode == ETrafficCarControl::PlayerProxy)
	{
		return ProxyVelocity;
	}
	// Sin fisica (LOD cinematico) APawn::GetVelocity lee el componente de movimiento de Chaos, desactivado y a cero: el
	// sensor frontal, el morro cinematico y los huecos de cambio de carril veian a casi todos los coches parados (en las
	// glorietas, filas a 4-7 km/h y paradas en seco detras del que se cruza).
	if (bKinematicLOD)
	{
		return GetActorForwardVector() * KinematicSpeedCmps;
	}
	return Super::GetVelocity();
}

void ATrafficCar::UpdateEmergencyVisuals()
{
	// Lo que hacia el Event Tick de cada Blueprint de coche (BP_TrafficCar_*), pero solo al cambiar el estado: con ~300
	// coches, comprobarlo en cada fotograma costaba 1,1-1,9 ms (Insights, 2026-12-05).
	if ((uint8)EmergencyState == AppliedEmergencyVisualState)
	{
		return;
	}
	AppliedEmergencyVisualState = (uint8)EmergencyState;
	if (!EmergencySphereComp.IsValid() || !EmergencyLightComp.IsValid())
	{
		TInlineComponentArray<USceneComponent*> Comps(this);
		for (USceneComponent* C : Comps)
		{
			if (C && C->GetFName() == TEXT("EmerencySphere")) { EmergencySphereComp = C; }
			else if (C && C->GetFName() == TEXT("EmergencyLight")) { EmergencyLightComp = C; }
		}
	}
	const bool bOn = EmergencyState == ETrafficEmergencyState::BrokenDown || EmergencyState == ETrafficEmergencyState::WaitingPolice;
	if (USceneComponent* C = EmergencySphereComp.Get()) { C->SetVisibility(bOn, false); }
	if (USceneComponent* C = EmergencyLightComp.Get()) { C->SetVisibility(bOn, false); }
}

void ATrafficCar::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, Tick);
	Super::Tick(DeltaTime);

	// Coche del jugador: sin IA; solo se mantiene su carril y su entrada en la lista para que la IA lo vea.
	if (ControlMode != ETrafficCarControl::AI)
	{
		UpdatePlayerLane(DeltaTime);
		return;
	}

	if (bUsePooling && !bPoolActive)
	{
		return;
	}

	UpdateEmergencyVisuals();
	TickMergeDiagnostics();

	// LOD: en modo cinematico se integra aqui el movimiento con los pedales/volante que la IA
	// dejo en el frame anterior (igual que la fisica, que aplica los inputs en el siguiente paso).
	// Se hace al principio para cubrir todos los return tempranos del Tick (averias, etc.).
	if (bKinematicLOD)
	{
		TickKinematicMotion(DeltaTime);
	}
	else
	{
		MeasureRideHeightIfGrounded(DeltaTime);
	}

	// Suavizado de freno independiente de los FPS (antes: -0.1 / -0.08 por frame).
	const UTrafficSettings* TrafficSettings = UTrafficSettings::Get();
	const float BrakeReleasePerTick =
		(TrafficSettings ? TrafficSettings->BrakeReleaseRatePerSec : 6.0f) * DeltaTime;
	const float CooperativeBrakeReleasePerTick =
		(TrafficSettings ? TrafficSettings->CooperativeBrakeReleaseRatePerSec : 4.8f) * DeltaTime;

	float DesiredThrottleInput = 0.f;
	float DesiredBrakeInput = MoveComp ? MoveComp->GetBrakeInput() : 0.f;

	Diag = FTrafficCarDiagnostics();
	Diag.Frame = GFrameCounter;
	Diag.bTickEarlyExit = true; // pasa a false al llegar a la fase de pedales

	if (EmergencyState == ETrafficEmergencyState::BrokenDown ||
		EmergencyState == ETrafficEmergencyState::WaitingPolice ||
		EmergencyState == ETrafficEmergencyState::BeingFixed)
	{
		Diag.bEmergencyState = true;
		ForceEmergencyStop();
		GatherVehicleData(EUpdateMode::Update);
		return;
	}

	// EMERGENCY VEHICLE ARRIVAL CHECK

	if (bIsEmergencyVehicle &&
		EmergencyTargetLane &&
		EmergencyTargetCar)
	{
		if (SplineActor == EmergencyTargetLane &&
			SplineActor->Spline)
		{
			const float MyS =
				GetCachedDistanceAlongSpline(SplineActor->Spline);

			const float DistToIncident =
				EmergencyTargetS - MyS;

			if (DistToIncident <= 700.f &&
				DistToIncident > -300.f)
			{
				EmergencyState =
					ETrafficEmergencyState::BeingFixed;

				if (MoveComp)
				{
					MoveComp->SetThrottleInput(0.f);
					MoveComp->SetBrakeInput(1.f);
					MoveComp->SetHandbrakeInput(true);
				}

				GatherVehicleData(EUpdateMode::Update);

				return;
			}
		}
	}

	if (bInRoadTransitionGrace && GetWorld())
	{
		const float Now = GetWorld()->GetTimeSeconds();
		if ((Now - RoadTransitionGraceStartTime) >= RoadTransitionSettleSec)
		{
			bInRoadTransitionGrace = false;
		}
	}

	GatherVehicleData(EUpdateMode::Update);
	VehicleLeader = ResolveEffectiveLeader();

	// EMERGENCY CORRIDOR

	if (bEmergencyCorridorActive &&
		!bIsEmergencyVehicle)
	{
		ApplyEmergencyCorridorBehaviour(DeltaTime);
	}

	// BROKEN / FIXING STATES

	if (EmergencyState == ETrafficEmergencyState::BrokenDown ||
		EmergencyState == ETrafficEmergencyState::WaitingPolice ||
		EmergencyState == ETrafficEmergencyState::BeingFixed)
	{
		Diag.bEmergencyState = true;
		ForceEmergencyStop();
		return;
	}

	// Mantener el cooldown vivo SIEMPRE, también cuando hay obstáculo.
	// Si no, un coche puede quedarse bloqueado en Cooldown frente al obstáculo.
	if (LaneChangeCooldown > 0.f)
	{
		LaneChangeCooldown -= DeltaTime;
	}
	// El cooldown cuenta desde que empieza la maniobra. Si se agota durante ella (maniobra mas larga que el cooldown,
	// lo normal a velocidad de autovia), al terminar se pasa a None; antes el coche se quedaba en Cooldown para
	// siempre y no volvia a cambiar de carril.
	if (LaneChangeCooldown <= 0.f && LaneChangeState == ELaneChangeState::Cooldown)
	{
		LaneChangeState = ELaneChangeState::None;
	}

	// ===================== OBSTACLE MANDATORY LANE CHANGE =====================
	// La deteccion en si (3 llamadas + fusion) es cara -- consultas de spline/overlap -- y no
	// hace falta repetirla cada frame: hay mucho margen de distancia antes de que importe.
	// Se refresca cada ObstacleLogicIntervalSec (o cada tick si bUseSplitTickLogic esta
	// desactivado) y el resultado se cachea; la reaccion (frenar, intentar cambiar de carril,
	// metricas) se sigue evaluando cada tick con el ultimo dato cacheado.
	if (bUseSplitTickLogic)
	{
		ObstacleLogicTimer -= DeltaTime;
	}

	if (!bUseSplitTickLogic || ObstacleLogicTimer <= 0.f)
	{
		if (bUseSplitTickLogic)
		{
			ObstacleLogicTimer =
				ObstacleLogicIntervalSec +
				FMath::FRandRange(0.f, ObstacleLogicIntervalSec * 0.35f);
		}

		float FreshObstacleDistCm = BIG_NUMBER;
		float FreshObstacleStopDistCm = BIG_NUMBER;

		float ClosureDistCm = BIG_NUMBER;
		float ClosureStopDistCm = BIG_NUMBER;

		const bool bHasPhysicalObstacle = FindObstacleAhead(FreshObstacleDistCm, FreshObstacleStopDistCm);
		const bool bHasLaneClosure = FindLaneClosureAhead(ClosureDistCm, ClosureStopDistCm);

		float QueuedObstacleDistCm = BIG_NUMBER;
		float QueuedObstacleStopDistCm = BIG_NUMBER;

		const bool bHasQueuedObstacle = TryGetQueuedObstacleFromLeader(QueuedObstacleDistCm, QueuedObstacleStopDistCm);

		bCachedAnyObstacleAhead = bHasPhysicalObstacle || bHasLaneClosure || bHasQueuedObstacle;

		if (bCachedAnyObstacleAhead)
		{
			const bool bUseLaneClosure =
				bHasLaneClosure &&
				(!bHasPhysicalObstacle || ClosureDistCm < FreshObstacleDistCm) &&
				(!bHasQueuedObstacle || ClosureDistCm < QueuedObstacleDistCm);

			const bool bUseQueuedObstacle =
				bHasQueuedObstacle &&
				(!bHasPhysicalObstacle || QueuedObstacleDistCm < FreshObstacleDistCm) &&
				(!bHasLaneClosure || QueuedObstacleDistCm < ClosureDistCm);

			if (bUseLaneClosure)
			{
				FreshObstacleDistCm = ClosureDistCm;
				FreshObstacleStopDistCm = ClosureStopDistCm;
			}
			else if (bUseQueuedObstacle)
			{
				FreshObstacleDistCm = QueuedObstacleDistCm;
				FreshObstacleStopDistCm = QueuedObstacleStopDistCm;
			}
		}

		CachedObstacleAheadDistCm = FreshObstacleDistCm;
		CachedObstacleAheadStopDistCm = FreshObstacleStopDistCm;
	}

	bHasObstacleAhead = false;
	bMandatoryObstacleAvoidance = false;
	DistanceToObstacleCm = BIG_NUMBER;
	DistanceToObstacleStopCm = BIG_NUMBER;

	float ObstacleDistCm = CachedObstacleAheadDistCm;
	float ObstacleStopDistCm = CachedObstacleAheadStopDistCm;

	if (bCachedAnyObstacleAhead)
	{
		bHasObstacleAhead = true;
		DistanceToObstacleCm = ObstacleDistCm;
		DistanceToObstacleStopCm = ObstacleStopDistCm;

		float MetricsObstacleDistCm = BIG_NUMBER;
		float MetricsObstacleStopDistCm = BIG_NUMBER;

		AActor* MetricsObstacle = GetCurrentObstacleAhead(MetricsObstacleDistCm, MetricsObstacleStopDistCm);

		if (MetricsObstacle)
		{
			if (UWorld* World = GetWorld())
			{
				if (UGameInstance* GI = World->GetGameInstance())
				{
					if (UTrafficMetricsSubsystem* Metrics =
						GI->GetSubsystem<UTrafficMetricsSubsystem>())
					{
						Metrics->NotifyVehicleAffectedByObstacle(
							this,
							MetricsObstacle,
							MetricsObstacleDistCm);

						const bool bWaitingBehindObstacle =
							GetForwardSpeedKmh() < 2.0f ||
							ObstacleQueueIndex > ObstacleMaxActiveQueueIndex;

						if (bWaitingBehindObstacle)
						{
							Metrics->NotifyVehicleWaitingBehindObstacle(
								this,
								MetricsObstacle,
								DeltaTime);
						}
					}
				}
			}
		}

		if (ObstacleAvoidanceFirstSeenTime <= -BIG_NUMBER * 0.5f)
		{
			ObstacleAvoidanceFirstSeenTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
		}

		bMandatoryObstacleAvoidance = ObstacleDistCm <= ObstacleMandatoryAvoidanceDistanceCm;
		ObstacleQueueIndex = GetObstacleQueueIndex(ObstacleDistCm);

		if (bMandatoryObstacleAvoidance)
		{
			// El obstáculo manda por encima de cambios normales o esperas de merge.
			// Si un coche llega al obstáculo estando en WaitingMerge, se puede quedar
			// bloqueado porque IsObstacleAvoidanceAllowed exige LaneChangeState == None.
			if (LaneChangeState == ELaneChangeState::WaitingMerge)
			{
				LaneChangeState = ELaneChangeState::None;

				PendingTargetLane = nullptr;
				PendingTargetS = -1.f;

				MergeConflictCar = nullptr;
				bMergeReservationGranted = false;
				ReservedMergeTargetS = -1.f;
				bOwnsMergeSlot = false;
				MergeSlotAcquireTime = -BIG_NUMBER;
			}

			// Si está parado delante de un obstáculo y solo le queda cooldown,
			// no dejamos que el cooldown mantenga la cola congelada.
			const float WaitTimeForObstacle =
				ObstacleAvoidanceFirstSeenTime > -BIG_NUMBER * 0.5f && GetWorld()
				? GetWorld()->GetTimeSeconds() - ObstacleAvoidanceFirstSeenTime
				: 0.f;

			if (LaneChangeState == ELaneChangeState::Cooldown &&
				GetForwardSpeedKmh() < 0.8f &&
				WaitTimeForObstacle >= 0.8f)
			{
				LaneChangeState = ELaneChangeState::None;
				LaneChangeCooldown = 0.f;
			}

			LaneChangeEvalTimer = FMath::Min(
				LaneChangeEvalTimer,
				FMath::Max(0.01f, ObstacleRetryIntervalSec)
			);
		}

		if (CanAttemptObstacleLaneChange(ObstacleDistCm))
		{
			const ELaneChangeState OldLaneChangeState = LaneChangeState;

			TryAvoidObstacleByLaneChange(ObstacleDistCm);

			const bool bStartedLaneChange =
				OldLaneChangeState != ELaneChangeState::Changing &&
				LaneChangeState == ELaneChangeState::Changing;

			if (bStartedLaneChange)
			{
				float LaneChangeObstacleDistCm = BIG_NUMBER;
				float LaneChangeObstacleStopDistCm = BIG_NUMBER;
				AActor* LaneChangeMetricsObstacle = GetCurrentObstacleAhead(LaneChangeObstacleDistCm, LaneChangeObstacleStopDistCm);

				if (MetricsObstacle)
				{
					if (UWorld* World = GetWorld())
					{
						if (UGameInstance* GI = World->GetGameInstance())
						{
							if (UTrafficMetricsSubsystem* Metrics =
								GI->GetSubsystem<UTrafficMetricsSubsystem>())
							{
								Metrics->NotifyObstacleLaneChange(this, LaneChangeMetricsObstacle);
							}
						}
					}
				}
			}
		
			const bool bFailedToAvoidObstacle =
				ObstacleStopDistCm < 120.f &&
				LaneChangeState != ELaneChangeState::Changing &&
				GetForwardSpeedKmh() < 1.0f;

			if (bFailedToAvoidObstacle && MetricsObstacle)
			{
				if (UWorld* World = GetWorld())
				{
					if (UGameInstance* GI = World->GetGameInstance())
					{
						if (UTrafficMetricsSubsystem* Metrics =
							GI->GetSubsystem<UTrafficMetricsSubsystem>())
						{
							Metrics->NotifyObstacleAvoidanceFailed(
								this,
								MetricsObstacle);
						}
					}
				}
			}
		}
	}
	else
	{
		ObstacleAvoidanceFirstSeenTime = -BIG_NUMBER;
		ObstacleQueueIndex = INDEX_NONE;
		DistanceToObstacleStopCm = BIG_NUMBER;
	}

	// ===================== CRUCES Y GLORIETAS =====================
	// La logica (binding del controlador, registro, ruta, liberacion a la salida) vive en
	// UpdateSlowIntersectionAndRoundaboutLogic y se refresca cada IntersectionLogicIntervalSec.
	// El bloque equivalente estaba comentado y nadie llamaba a esa funcion: cruces y glorietas
	// no funcionaban (los coches pasaban al siguiente carril sin ceder).
	if (bUseSplitTickLogic)
	{
		IntersectionLogicTimer -= DeltaTime;
		if (IntersectionLogicTimer <= 0.f)
		{
			IntersectionLogicTimer = IntersectionLogicIntervalSec;
			UpdateSlowIntersectionAndRoundaboutLogic(DeltaTime);
		}
	}
	else
	{
		UpdateSlowIntersectionAndRoundaboutLogic(DeltaTime);
	}


	{
		// Chaos eleva al cuadrado el volante (curva de entrada por defecto): pedir 0,12 aplica 0,014. El controlador esta
		// ajustado en ciudad con esa curva, pero a velocidad de autovia las correcciones son pequenas y se perdian: el
		// coche iba ~0,7 m desplazado hacia fuera en curva y el tope por giro lo dejaba a ~75 km/h. Por encima de
		// ~55 km/h se compensa la curva (mezcla hasta 85 km/h), sin tocar la conduccion urbana.
		const float CompW = FMath::SmoothStep(55.f, 85.f, GetForwardSpeedKmh());
		float SteerCmd = CalculateSteeringInput(SplineActor);
		// Integral lenta del desvio lateral (solo autovia, fuera de cambios de carril): el controlador de rumbo + pure
		// pursuit deja el coche desplazado hacia fuera en curvas largas.
		// (Probada tambien en ciudad, sumada tras la curva del volante: el desvio tipico a 25-55 km/h subio de 40 a
		// 70 cm. En ciudad se compensa en los datos: ajuste_firme.py da mas holgura por el exterior de las curvas.)
		if (CompW <= 0.f)
		{
			SteerIntegral = 0.f;
		}
		else if (LaneChangeState != ELaneChangeState::Changing && !IsIntersectionTurnActive())
		{
			SteerIntegral = FMath::Clamp(SteerIntegral - SteerIntegralGain * CompW * (LastCrossTrackCm / 100.f) * DeltaTime, -0.06f, 0.06f);
		}
		SteerCmd = FMath::Clamp(SteerCmd + SteerIntegral * CompW, -1.f, 1.f);
		const float SteerOut = CompW > 0.f
			? FMath::Lerp(SteerCmd, InvertSteeringInputCurve(MoveComp->SteeringInputRate, SteerCmd), CompW)
			: SteerCmd;
		MoveComp->SetSteeringInput(SteerOut);
	}
	MoveComp->SetBrakeInput(CalculateBrakeInput(SplineActor, OffsetTangentLocation));

	USplineComponent* Spline = SplineActor ? SplineActor->FindComponentByClass<USplineComponent>() : nullptr;
	float distToEnd = TNumericLimits<float>::Max();
	FVector endPoint = FVector::ZeroVector;

	if (Spline)
	{
		const float s_me = GetCachedDistanceAlongSpline(Spline);
		const float length = Spline->GetSplineLength();
		distToEnd = FMath::Max(0.f, length - s_me);
		endPoint = Spline->GetLocationAtDistanceAlongSpline(length, ESplineCoordinateSpace::World);
	}

	// ===================== TARGET SPEED CORE =====================
	const float curvature_cmps = ComputeSafeSpeed_Cmps(SplineActor);
	const float managedIntersectionCmps = FMath::Min(ComputeManagedIntersectionTargetSpeed_Cmps(), ComputeIntersectionTurnSpeed_Cmps());
	const float roundaboutCmps = ComputeRoundaboutTargetSpeed_Cmps();
	float obstacleCmps = ComputeObstacleTargetSpeed_Cmps();

	if (LaneChangeState == ELaneChangeState::Changing)
	{
		float PendingObstacleDist = BIG_NUMBER;

		if (IsPendingLaneBlockedByObstacle(PendingObstacleDist))
		{
			const float PendingObstacleAbortDistanceCm =
				FMath::Max(1200.f, VehicleLengthCm * 2.5f);

			const bool bPendingObstacleReallyClose =
				PendingObstacleDist <= PendingObstacleAbortDistanceCm;

			if (bPendingObstacleReallyClose && LaneChangeProgress < 0.60f)
			{
				AbortLaneChangeToPreviousLane();
				obstacleCmps = BIG_NUMBER;
			}
			else if (bPendingObstacleReallyClose)
			{
				obstacleCmps = FMath::Min(
					obstacleCmps,
					KmhToCmps(FMath::Max(ObstacleCreepSpeedKmh, 6.f))
				);
			}
			else
			{
				// Hay algo en el carril destino, pero está lejos.
				// No abortamos un cambio ya iniciado por eso.
				obstacleCmps = BIG_NUMBER;
			}
		}
		else
		{
			obstacleCmps = BIG_NUMBER;
		}
	}

	const float safe_cmps = FMath::Min3(
		curvature_cmps,
		managedIntersectionCmps,
		roundaboutCmps
	);

	const float final_safe_cmps = FMath::Min(safe_cmps, obstacleCmps);

	// Con el controlador por aceleracion, el IDM se evalua a horizonte PedalTrackingTimeSec:
	// (follow - v) / horizonte == aceleracion IDM, en vez de un objetivo a un solo tick vista
	// (v + a*dt) que el control P apenas convertia en pedal.
	// Parado o casi: horizonte de 0,6 s. A un tick vista el objetivo del IDM al arrancar es ~0,3 km/h, salta el
	// freno de parada (< 1 km/h) y el coche no vuelve a arrancar aunque el de delante ya se haya ido: las colas se
	// congelaban una tras otra hasta bloquear la red. Si el hueco no da, el IDM sigue pidiendo frenar.
	const float IDMHorizonSec = bUseFeedforwardPedalController
		? FMath::Max(0.2f, PedalTrackingTimeSec)
		: (FMath::Abs(GetForwardSpeedCmps()) < 150.f ? FMath::Max(DeltaTime, 0.6f) : DeltaTime);
	// Los perfiles de parada (linea de ceda/stop, entrada a glorieta) se aplican como limite directo mas abajo;
	// no se usan como velocidad deseada del IDM: con el IDM a un tick vista, al acercarse a la linea su objetivo
	// caia por debajo de 1 km/h, saltaba el freno de parada y el coche se quedaba clavado metros antes.
	const float idm_free_cmps = FMath::Min(curvature_cmps, obstacleCmps);
	const float follow_cmps = ComputeIDMTargetSpeed_Cmps(SplineActor, idm_free_cmps, IDMHorizonSec);
	const float end_cmps = ComputeEndOfLaneSpeed_Cmps(SplineActor);

	float path_cmps = FMath::Min(curvature_cmps, end_cmps);
	if (bInRoadTransitionGrace)
	{
		path_cmps *= 0.85f;
	}

	float CoopSpeedFactor = 1.0f;
	float CoopExtraHeadwaySec = 0.0f;
	float CoopBrakeStrength = 0.0f;
	const bool bCooperatingAtMerge = ShouldCooperateAtMerge(CoopSpeedFactor, CoopExtraHeadwaySec, CoopBrakeStrength);

	const float LaneLimitKmh =
		(SplineActor && SplineActor->bOverrideSpeedLimit)
		? GetCurrentLaneSpeedLimitKmh()
		: SpeedLimitKmh;

	const float EffectiveSpeedLimitKmh =
		(SplineActor && SplineActor->bOverrideSpeedLimit)
		? GetPreviewedLaneSpeedLimitKmh()
		: SpeedLimitKmh;

	// Velocidad deseada del conductor respecto al limite (sin perfil: el limite).
	const float free_cmps =
		KmhToCmps(FMath::Min(MaxSpeedKmh, EffectiveSpeedLimitKmh * GetDriverSpeedVsLimit()));

	const bool bManagedIntersectionStop = ShouldStopForManagedIntersection();
	const bool bRoundaboutStop = ShouldStopForRoundabout();

	const bool bQueuedManagedApproach =
		ActiveIntersectionController &&
		SplineActor &&
		SplineActor->bIsIntersectionApproach &&
		!ActiveIntersectionController->HasEnterPermission(this) &&
		ActiveIntersectionController->IsVehicleQueued(this);

	const bool bQueuedNonHeadManagedApproach =
		bQueuedManagedApproach &&
		!ActiveIntersectionController->IsHeadVehicle(this);

	bool bCloseLeaderNeedsFullStop = false;

	if (ATrafficCar* LeaderCar = Cast<ATrafficCar>(VehicleLeader))
	{
		const bool bLeaderObstacleEnteringThisLane =
			LeaderCar->LaneChangeState == ELaneChangeState::Changing &&
			LeaderCar->bCurrentLaneChangeByObstacle &&
			LeaderCar->PendingTargetLane == SplineActor;

		const bool bLeaderObstacleLeavingThisLane =
			LeaderCar->LaneChangeState == ELaneChangeState::Changing &&
			LeaderCar->bCurrentLaneChangeByObstacle &&
			LeaderCar->PreviousSpline == SplineActor;

		const bool bLeaderIsObstacleLaneChanger = bLeaderObstacleEnteringThisLane || bLeaderObstacleLeavingThisLane;

		if (Spline)
		{
			float GapCm = BIG_NUMBER;
			float DvCmps = 0.f;
			float VMeCmps = 0.f;
			float VLeadCmps = 0.f;

			if (GetLeaderGapAndDv(
				Spline,
				LeaderCar,
				GapCm,
				DvCmps,
				VMeCmps,
				VLeadCmps))
			{
				const float NormalHardStopGapCm = FMath::Max(MinGapCm * 1.55f, VehicleLengthCm * 1.45f);
				const float ObstacleEnteringHardStopGapCm = FMath::Max(420.f, VehicleLengthCm * 0.85f);
				const float ObstacleLeavingHardStopGapCm = FMath::Max(850.f, VehicleLengthCm * 1.65f);

				const float EffectiveHardStopGapCm =
					bLeaderObstacleLeavingThisLane
					? ObstacleLeavingHardStopGapCm
					: (bLeaderObstacleEnteringThisLane
						? ObstacleEnteringHardStopGapCm
						: NormalHardStopGapCm);

				const bool bClosingFast = DvCmps > KmhToCmps(2.0f);

				const float TTC =
					DvCmps > 1.f
					? GapCm / DvCmps
					: BIG_NUMBER;

				const bool bRealDanger =
					GapCm <= EffectiveHardStopGapCm ||
					(
						bLeaderObstacleLeavingThisLane &&
						bClosingFast &&
						TTC < 1.20f
					) ||
					(
						bLeaderObstacleEnteringThisLane &&
						bClosingFast &&
						TTC < 0.38f
					);

				bCloseLeaderNeedsFullStop = bRealDanger;
			}
		}
	}

	bool bRoundaboutHardStopZone = false;

	if (bRoundaboutStop && SplineActor && SplineActor->bIsRoundaboutApproach)
	{
		const float DistToEndRoundabout = GetDistanceToIntersection();

		const float StopLineDist =
			DistToEndRoundabout -
			FMath::Max(0.f, SplineActor->RoundaboutStopLineDistanceCm);

		bRoundaboutHardStopZone =
			StopLineDist <= FMath::Max(
				90.f,
				SplineActor->RoundaboutEntryCommitDistanceCm + 40.f
			);
	}

	//float ObstacleStopDistCm = BIG_NUMBER;
	const bool bObstacleStopZone = bHasObstacleAhead && ObstacleStopDistCm <= FMath::Max(ObstacleHardBrakeDistanceCm + 80.f, VehicleLengthCm * 0.45f);
	const bool bObstacleQueueWaiting = bMandatoryObstacleAvoidance && ObstacleQueueIndex > ObstacleMaxActiveQueueIndex;

	float min_cmps =
		(bManagedIntersectionStop ||
		 bQueuedManagedApproach ||
		 bRoundaboutHardStopZone ||
		 bCloseLeaderNeedsFullStop ||
		 bObstacleStopZone)
		? 0.f
		: KmhToCmps(MinSpeedKmh);

	min_cmps = FMath::Min(min_cmps, free_cmps);
	// La velocidad minima de crucero nunca puede imponerse a los limites de seguridad (curva, glorieta, cruce,
	// obstaculo, fin de carril). Con el perfil de carretera (minimo ~45 km/h) los coches entraban en las glorietas
	// y en las curvas cerradas sin frenar.
	min_cmps = FMath::Min3(min_cmps, final_safe_cmps, end_cmps);
	// Ni a ir mas despacio para meterse detras del que va a la par: con el minimo de 45 km/h, si la autovia iba a 45 el
	// coche no se quedaba atras nunca y llegaba al final sin hueco.
	// Y la incorporacion: quedarse detras del que va a su altura; o, si colabora, dejar hueco al que entra.
	const float merge_cap_cmps = FMath::Min3(ComputeHighwayMergeCapCmps(), ComputeMergeCapCmps(), ComputeMergeCoopCapCmps());
	min_cmps = FMath::Min(min_cmps, merge_cap_cmps);
	// Glorieta de varios carriles: el primero de detras abre hueco al de otro anillo que pone el intermitente para pasarse
	// al mio (tambien por debajo del minimo: si no, iban a la par y el hueco no salia nunca).
	const float rbx_courtesy_cap_cmps = RbxCourtesyCapCmps();
	min_cmps = FMath::Min(min_cmps, rbx_courtesy_cap_cmps);

	float raw_target_cmps = 0.f;

	if (bQueuedNonHeadManagedApproach)
	{
		raw_target_cmps = FMath::Clamp(
			FMath::Min(path_cmps, managedIntersectionCmps),
			0.f,
			free_cmps
		);
	}
	else
	{
		raw_target_cmps = FMath::Clamp(
			FMath::Min3(final_safe_cmps, follow_cmps, end_cmps),
			0.f,
			free_cmps
		);
	}

	if (bObstacleQueueWaiting)
	{
		const float WaitingCapKmh =
			ObstacleQueueIndex <= ObstacleMaxActiveQueueIndex + 2
			? FMath::Max(ObstacleQueueCreepSpeedKmh, 2.0f)
			: FMath::Max(ObstacleQueueCreepSpeedKmh, 1.2f);

		raw_target_cmps = FMath::Min(
			raw_target_cmps,
			KmhToCmps(WaitingCapKmh)
		);
	}

	// Si hay obstáculo, solo compactamos la cola si NO estamos demasiado cerca.
	// El coche cabeza no debe "empujar" hasta el obstáculo a 10 km/h.
	if (bHasObstacleAhead && bMandatoryObstacleAvoidance && LaneChangeState == ELaneChangeState::None)
	{
		const float HeadVehicleProtectedStopCm = FMath::Max(1100.f, VehicleLengthCm * 2.2f);
		const float QueueVehicleProtectedStopCm = FMath::Max(800.f, VehicleLengthCm * 1.6f);
		const bool bIsHeadOfObstacleQueue = ObstacleQueueIndex <= 0;
		const float ProtectedStopCm = bIsHeadOfObstacleQueue ? HeadVehicleProtectedStopCm: QueueVehicleProtectedStopCm;
		const bool bStillSafeToApproachObstacle = ObstacleStopDistCm > ProtectedStopCm;

		if (bStillSafeToApproachObstacle)
		{
			const float ApproachSpeedKmh = bIsHeadOfObstacleQueue ? 5.0f: 4.0f;

			raw_target_cmps = FMath::Max(raw_target_cmps, KmhToCmps(ApproachSpeedKmh));
			raw_target_cmps = FMath::Min(raw_target_cmps, KmhToCmps(6.0f));
		}
	}

	// Si estoy en cola por obstáculo y tengo hueco delante, debo seguir acercándome despacio al obstáculo.
	// Evita huecos enormes entre coches o entre el coche y el obstáculo.
	if (bHasObstacleAhead && bMandatoryObstacleAvoidance && LaneChangeState != ELaneChangeState::Changing && ObstacleQueueIndex > 0)
	{
		float CompactDistCm = BIG_NUMBER;
		float CompactStopDistCm = BIG_NUMBER;

		if (FindObstacleAhead(CompactDistCm, CompactStopDistCm))
		{
			float GapCm = BIG_NUMBER;
			float DvCmps = 0.f;
			float VMeCmps = 0.f;
			float VLeadCmps = 0.f;

			const bool bHasUsableLeader = Spline && VehicleLeader && GetLeaderGapAndDv(Spline, VehicleLeader, GapCm, DvCmps, VMeCmps, VLeadCmps);
			const float DesiredCompactGapCm = FMath::Max(700.f, VehicleLengthCm * 1.25f);
			const bool bFrontGapIsLarge = !bHasUsableLeader || GapCm > DesiredCompactGapCm;
			const float CompactProtectionCm = FMath::Max(900.f, VehicleLengthCm * 1.8f);
			const bool bStillFarFromObstacleStop = CompactStopDistCm > CompactProtectionCm;

			if (bFrontGapIsLarge && bStillFarFromObstacleStop)
			{
				const float QueueSpeedKmh =
					ObstacleQueueIndex <= ObstacleMaxActiveQueueIndex
					? FMath::Max(ObstacleQueueCreepSpeedKmh, 1.8f)
					: FMath::Max(ObstacleQueueCreepSpeedKmh, 1.2f);

				raw_target_cmps = FMath::Max(raw_target_cmps, KmhToCmps(QueueSpeedKmh));
				raw_target_cmps = FMath::Min(raw_target_cmps, KmhToCmps(2.5f));
			}
		}
	}

	if (bCloseLeaderNeedsFullStop)
	{
		if (ATrafficCar* LeaderCar = Cast<ATrafficCar>(VehicleLeader))
		{
			const float LeaderSpeedCmps =
				LeaderCar->MoveComp
				? FMath::Max(0.f, LeaderCar->GetForwardSpeedCmps())
				: 0.f;

			raw_target_cmps = FMath::Min(
				raw_target_cmps,
				FMath::Max(KmhToCmps(4.f), LeaderSpeedCmps * 0.85f)
			);
		}
		else
		{
			raw_target_cmps = FMath::Min(raw_target_cmps, KmhToCmps(5.f));
		}
	}

	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	if (ForcedPostTransitionLeader.IsValid() && Now <= ForcedPostTransitionLeaderUntil)
	{
		const float LeaderCapCmps =
			KmhToCmps(ForcedPostTransitionLeader->GetForwardSpeedKmh() + PostTransitionLeaderSpeedMarginKmh);

		raw_target_cmps = FMath::Min(raw_target_cmps, LeaderCapCmps);
	}

	if (bCooperatingAtMerge)
	{
		raw_target_cmps *= CoopSpeedFactor;
	}

	raw_target_cmps = FMath::Min(raw_target_cmps, rbx_courtesy_cap_cmps);

	if (bManagedIntersectionStop)
	{
		raw_target_cmps = FMath::Max(0.f, raw_target_cmps);
	}

	const bool bObstacleLaunchActive = GetWorld() && GetWorld()->GetTimeSeconds() <= ObstacleLaunchUntil;

	if (bObstacleLaunchActive && !bCloseLeaderNeedsFullStop)
	{
		const float LaunchTargetCmps = KmhToCmps(ObstacleMergeLaunchTargetKmh);
		raw_target_cmps = FMath::Max(raw_target_cmps, FMath::Min(LaunchTargetCmps, free_cmps));
		min_cmps = FMath::Min(FMath::Max(min_cmps, KmhToCmps(4.0f)), free_cmps);
	}

	if (GetWorld() && GetWorld()->GetTimeSeconds() <= PostTransitionSafetyUntil)
	{
		const float ActivePostTransitionCapKmh = bObstacleLaunchActive ? ObstaclePostTransitionSpeedCapKmh: PostTransitionSpeedCapKmh;
		raw_target_cmps = FMath::Min(raw_target_cmps, KmhToCmps(ActivePostTransitionCapKmh));
	}

	const bool bObstacleEmergencyStop = bHasObstacleAhead && LaneChangeState != ELaneChangeState::Changing && ObstacleStopDistCm <= FMath::Max(650.f, VehicleLengthCm * 1.35f);

	if (bObstacleEmergencyStop)
	{
		raw_target_cmps = 0.f;
		SmoothedTargetSpeedCmps = 0.f;
	}

	// Giro pendiente hacia el carril (p. ej. al salir de un cruce): v <= sqrt(a_lat * R).
	float turn_cap_cmps = BIG_NUMBER;
	if (PursuitTurnLateralAccelCmps2 > 0.f && LastPursuitTurnRadiusCm < 1.0e6f)
	{
		turn_cap_cmps = FMath::Sqrt(PursuitTurnLateralAccelCmps2 * GetDriverCurveLatFactor() * LastPursuitTurnRadiusCm);
		raw_target_cmps = FMath::Min(raw_target_cmps, turn_cap_cmps);
	}

	// Autovia: no adelantar por la derecha (art. 82 RGC) y dejar hueco a quien senaliza hacia mi carril.
	const float neighbor_cap_cmps = ComputeHighwayNeighborCapCmps();
	raw_target_cmps = FMath::Min(raw_target_cmps, neighbor_cap_cmps);
	raw_target_cmps = FMath::Min(raw_target_cmps, merge_cap_cmps);

	Diag.MinKmh = CmpsToKmh(min_cmps);
	Diag.RawKmh = CmpsToKmh(FMath::Min(raw_target_cmps, 1.0e6f));
	Diag.MergeCapKmh = CmpsToKmh(FMath::Min(merge_cap_cmps, 1.0e6f));
	Diag.NeighborCapKmh = CmpsToKmh(FMath::Min(neighbor_cap_cmps, 1.0e6f));
	Diag.TurnCapKmh = CmpsToKmh(FMath::Min(turn_cap_cmps, 1.0e6f));
	Diag.RbxCourtesyKmh = CmpsToKmh(FMath::Min(rbx_courtesy_cap_cmps, 1.0e6f));

	float desired_target_cmps = FMath::Clamp(raw_target_cmps, min_cmps, free_cmps);
	const float curr_cmps = MoveComp ? GetForwardSpeedCmps() : 0.f;

	// Casi parado y el objetivo pide parar o ir mas despacio: aplicarlo ya (el suavizado bajaba el objetivo poco a
	// poco y el coche, recien detenido, volvia a avanzar unos centimetros y a parar).
	if (curr_cmps < 150.f && desired_target_cmps < SmoothedTargetSpeedCmps)
	{
		SmoothedTargetSpeedCmps = desired_target_cmps;
	}

	// Sensor frontal: limite final que no se salta ningun otro termino (ni la velocidad minima ni los arranques).
	const float SensorCapCmps = GetForwardSensorCapCmps(curr_cmps);
	if (SensorCapCmps < desired_target_cmps)
	{
		desired_target_cmps = SensorCapCmps;
		// Sin esperar al suavizado del objetivo: frenar ya.
		SmoothedTargetSpeedCmps = FMath::Min(SmoothedTargetSpeedCmps, SensorCapCmps);
	}

	// Tiempo de reaccion del conductor al arrancar desde parado (cola que se pone en marcha, permiso en la linea).
	{
		const float Delayed = ApplyStartReactionDelay(desired_target_cmps, curr_cmps, bManagedIntersectionStop || bRoundaboutStop);
		if (Delayed < desired_target_cmps)
		{
			desired_target_cmps = Delayed;
			SmoothedTargetSpeedCmps = FMath::Min(SmoothedTargetSpeedCmps, Delayed);
		}
	}

	// Bajada del objetivo: al menos tan rapida como la deceleracion que pide el IDM, para que el
	// suavizado no retrase la frenada de seguimiento hasta que salte el frenazo TTC.
	float InterpDownCmps2 = TargetSpeedInterpDownCmps;
	if (bUseFeedforwardPedalController && follow_cmps < curr_cmps)
	{
		InterpDownCmps2 = FMath::Max(InterpDownCmps2, 1.1f * (curr_cmps - follow_cmps) / IDMHorizonSec);
	}

	const float InterpSpeed =
		desired_target_cmps >= SmoothedTargetSpeedCmps
		? TargetSpeedInterpUpCmps
		: InterpDownCmps2;

	SmoothedTargetSpeedCmps = FMath::FInterpConstantTo(
		SmoothedTargetSpeedCmps,
		desired_target_cmps,
		DeltaTime,
		InterpSpeed
	);

	const float target_cmps = SmoothedTargetSpeedCmps;
	// Plan de velocidad sin el IDM (perfiles de linea, curvas, obstaculos, fin de carril) y ritmo al que baja:
	// lo usa el freno anticipado. No se usa el objetivo suavizado porque el IDM a un tick vista es ~la velocidad
	// actual y se realimentaria con la propia frenada (el coche acababa parando metros antes de la linea).
	const float PedalPlanCmps = FMath::Min(FMath::Min(final_safe_cmps, end_cmps), free_cmps);
	const float PedalPlanDropCmps2 = (PrevPedalTargetCmps >= 0.f && PrevPedalTargetCmps < 1.0e6f && DeltaTime > KINDA_SMALL_NUMBER)
		? (PrevPedalTargetCmps - PedalPlanCmps) / DeltaTime : 0.f;
	PrevPedalTargetCmps = PedalPlanCmps;
	TargetSpeedKmh = CmpsToKmh(target_cmps);

	// ---- Diagnostico: que factor limita la velocidad ----
	Diag.FreeKmh = CmpsToKmh(free_cmps);
	Diag.CurvatureKmh = CmpsToKmh(FMath::Min(curvature_cmps, 1.0e6f));
	Diag.IntersectionKmh = CmpsToKmh(FMath::Min(managedIntersectionCmps, 1.0e6f));
	Diag.RoundaboutKmh = CmpsToKmh(FMath::Min(roundaboutCmps, 1.0e6f));
	Diag.ObstacleKmh = CmpsToKmh(FMath::Min(obstacleCmps, 1.0e6f));
	Diag.FollowKmh = CmpsToKmh(FMath::Min(follow_cmps, 1.0e6f));
	Diag.EndOfLaneKmh = CmpsToKmh(FMath::Min(end_cmps, 1.0e6f));
	Diag.TargetKmh = TargetSpeedKmh;
	Diag.DesiredKmh = CmpsToKmh(desired_target_cmps);
	Diag.SensorKmh = CmpsToKmh(FMath::Min(SensorCapCmps, 1.0e6f));
	Diag.SensorGapCm = SensorGapCm;
	Diag.SensorBlocker = SensorBlocker ? SensorBlocker->GetName() : FString();
	Diag.bCooperatingAtMerge = bCooperatingAtMerge;
	Diag.bManagedIntersectionStop = bManagedIntersectionStop;
	Diag.bRoundaboutStop = bRoundaboutStop;
	Diag.bObstacleStopZone = bObstacleStopZone;
	Diag.bObstacleQueueWaiting = bObstacleQueueWaiting;
	Diag.bCloseLeaderFullStop = bCloseLeaderNeedsFullStop;
	Diag.bObstacleEmergencyStop = bObstacleEmergencyStop;
	Diag.bPostTransitionCap = GetWorld() && GetWorld()->GetTimeSeconds() <= PostTransitionSafetyUntil;
	if (Spline && VehicleLeader)
	{
		float DiagGap = 0.f, DiagDv = 0.f, DiagVMe = 0.f, DiagVLd = 0.f;
		if (GetLeaderGapAndDv(Spline, VehicleLeader, DiagGap, DiagDv, DiagVMe, DiagVLd))
		{
			Diag.bHasLeader = true;
			Diag.LeaderGapCm = DiagGap;
			Diag.LeaderSpeedKmh = CmpsToKmh(DiagVLd);
			Diag.LeaderTTCSec = DiagDv > 1.f ? DiagGap / DiagDv : 999.f;
		}
	}

	// ===================== ENTRADA / TRANSICIÓN DE INTERSECCIÓN =====================
	if (ActiveIntersectionController && SplineActor && SplineActor->bIsIntersectionApproach)
	{
		const float DistToIntersection = GetDistanceToIntersection();
		const float StopLineDist = DistToIntersection - FMath::Max(0.f, ActiveIntersectionController->StopLineDistanceCm);

		const bool bCloseEnoughToCommit =
			StopLineDist <= FMath::Max(120.f, SplineActor->EntryCommitDistanceCm);

		if (ActiveIntersectionController->HasEnterPermission(this) &&
			DesiredExitRoad &&
			bCloseEnoughToCommit)
		{
			if (!bHasActiveIntersectionOccupancy)
			{
				ActiveIntersectionController->NotifyVehicleEntered(this);
				bHasActiveIntersectionOccupancy = true;
			}

			// Giro en curso: se mantiene su velocidad en el carril de salida hasta alinearse con el.
			IntersectionTurnCapCmps = GetIntersectionTurnSpeedCmps(DesiredExitRoad);
			IntersectionTurnLane = DesiredExitRoad;
			IntersectionTurnFromLane = SplineActor;
			CommitRoadTransition(DesiredExitRoad, 50.f);
			IntersectionDriveState = EIntersectionDriveState::Crossing;
			return;
		}
	}
	else if (SplineActor && SplineActor->bIsRoundaboutApproach)
	{
		const float DistToEnd = GetDistanceToIntersection();

		const bool bCloseEnoughToCommit =
			DistToEnd <= FMath::Max(120.f, SplineActor->RoundaboutEntryCommitDistanceCm);

		if (ActiveRoundaboutController &&
			ActiveRoundaboutController->HasEnterPermission(this) &&
			bCloseEnoughToCommit)
		{
			if (ActiveRoundaboutController->RingLane)
			{
				const float EntryS = ActiveRoundaboutController->GetEntrySForApproach(SplineActor);
				const ASplineRoad* FromApproach = SplineActor;
				const bool bCommitted = CommitRoadTransitionExplicitS(ActiveRoundaboutController->RingLane, EntryS);

				if (bCommitted)
				{
					RbxNoteEnter(FromApproach);
					ActiveRoundaboutController->NotifyVehicleEntered(this);

					RoundaboutEntryStartSOnRing = EntryS;
					RoundaboutEntryStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

					RoundaboutDriveState = ERoundaboutDriveState::Entering;
					return;
				}

				DesiredThrottleInput = 0.f;
				DesiredBrakeInput = FMath::Max(DesiredBrakeInput, TransitionBlockedBrakeStrength);

				return;
			}
		}
	}
	else if (SplineActor && SplineActor->bIsRoundaboutRing)
	{
		RbxNoteRing();
		// Carril interior de una glorieta de varios carriles: pasarse al exterior antes de la salida.
		if (ActiveRoundaboutController && ActiveRoundaboutController->OuterRing && DesiredRoundaboutExitRoad)
		{
			TryRoundaboutRingTransfer();
		}
		else if (ActiveRoundaboutController && DesiredRoundaboutExitRoad)
		{
			const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
			const float ExitS = ActiveRoundaboutController->GetExitSForExitLane(DesiredRoundaboutExitRoad);

			if (ExitS >= 0.f)
			{
				const float Len = SplineActor->Spline->GetSplineLength();

				float DistToExit = ExitS - MyS;
				if (DistToExit < 0.f)
				{
					DistToExit += Len;
				}

				RbxTrackPass(SplineActor, DistToExit, Len, false);

				if (DistToExit <= RoundaboutExitLookAheadCm)
				{
					const FVector ExitPointOnRing =
						SplineActor->Spline->GetLocationAtDistanceAlongSpline(
							ExitS,
							ESplineCoordinateSpace::World
						);

					const float WorldDistToExitPoint =
						FVector::Dist2D(GetActorLocation(), ExitPointOnRing);

					const bool bPhysicallyCloseToExit =
						WorldDistToExitPoint <= RoundaboutExitPhysicalToleranceCm;

					float ExitGap = BIG_NUMBER;
					const bool bExitBlocked = IsDesiredRoundaboutExitBlocked(ExitGap);

					bool bHasExitReservation = false;

					if (!bExitBlocked && ActiveRoundaboutController && DesiredRoundaboutExitRoad)
					{
						bHasExitReservation =
							ActiveRoundaboutController->HasExitReservation(this, DesiredRoundaboutExitRoad) ||
							ActiveRoundaboutController->TryAcquireExitReservation(this, DesiredRoundaboutExitRoad);
					}

					// Registro (GLORIETA_SALIDA_PERDIDA): que condicion fallo en la ventana de salida.
					++RbxPass.WinFrames;
					RbxPass.MinWorldDist = FMath::Min(RbxPass.MinWorldDist, WorldDistToExitPoint);
					if (!bPhysicallyCloseToExit) { ++RbxPass.FarFrames; }
					if (bExitBlocked) { ++RbxPass.BlockedFrames; RbxPass.MinBlockGap = FMath::Min(RbxPass.MinBlockGap, ExitGap); }
					else if (!bHasExitReservation) { ++RbxPass.NoResFrames; }

					if (bPhysicallyCloseToExit && !bExitBlocked && bHasExitReservation)
					{
						const bool bCommitted = CommitRoadTransitionExplicitS(DesiredRoundaboutExitRoad, 50.f);
						if (!bCommitted)
						{
							++RbxPass.CommitFails;
						}

						if (bCommitted)
						{
							RbxLastRing = nullptr;
							RbxResetPass();
							if (ActiveRoundaboutController)
							{
								ActiveRoundaboutController->NotifyVehicleExitedRing(this);
								++ActiveRoundaboutController->GetOuterController()->StatExited;
							}

							if (MoveComp)
							{
								MoveComp->SetHandbrakeInput(false);
							}

							RoundaboutDriveState = ERoundaboutDriveState::Leaving;
							return;
						}
					}
				}
			}
		}
	}
	else if (distToEnd <= NextRoadTransitionTriggerCm)
	{
		TryTransitionToNextRoad();
	}

	const bool bForcedMergeLane =
		(SplineActor && SplineActor->bIsForcedMergeLane && SplineActor->MergeTargetLane);

	const bool bHasContinuation = HasUsableNextRoad() || bForcedMergeLane;
	// Borde de una red abierta: sale de la red sin parar.
	if (!bHasContinuation && SplineActor && SplineActor->bOpenEnd && bUsePooling && distToEnd <= 400.f)
	{
		RequestReturnToPool();
		return;
	}
	bEndStopActive = (!bHasContinuation && distToEnd <= StopHaltCm);
	Diag.bEndStop = bEndStopActive;

	if (bEndStopActive)
	{
		DrawDebugSphere(GetWorld(), endPoint, 40.f, 12, FColor(170, 0, 170), false, 0.f, 0, 2.f);

		if (bUsePooling)
		{
			if (GetWorld() && (GetWorld()->GetTimeSeconds() - LastRoadTransitionTime) > 2.0f)
			{
				RequestReturnToPool();
				return;
			}
		}

		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(1.f);
		MoveComp->SetHandbrakeInput(true);
		MoveComp->SetSteeringInput(0.f);

		if (MoveComp && bHasObstacleAhead && LaneChangeState != ELaneChangeState::Changing && ObstacleStopDistCm <= FMath::Max(450.f, VehicleLengthCm))
		{
			MoveComp->SetThrottleInput(0.f);
			MoveComp->SetBrakeInput(1.f);

			if (GetForwardSpeedKmh() < 1.0f)
			{
				MoveComp->SetHandbrakeInput(true);
			}
		}

		return;
	}

	bool bEmergencyBrake = false;

	if (Spline && VehicleLeader)
	{
		float gap, dv, v_me, v_ld;
		if (GetLeaderGapAndDv(Spline, VehicleLeader, gap, dv, v_me, v_ld))
		{
			if (dv > 0.f)
			{
				const float ttc = gap / FMath::Max(1.f, dv);
				bool bTTCDanger = ttc < TTCBrakeSec || gap < MinGapCm * 0.9f;
				float TTCBrake = 1.f;

				if (bTTCDanger && bGradedTTCBrake)
				{
					// Deceleracion necesaria para igualar la velocidad del lider antes de comerse
					// el hueco de parada. Si es asumible con frenada comoda, el IDM ya se encarga.
					const float SpaceCm = FMath::Max(30.f, gap - MinGapCm * 0.35f);
					const float RequiredDecelCmps2 = (dv * dv) / (2.f * SpaceCm);
					const float ComfortCmps2 = FMath::Max(100.f, IDM_ComfortableDecelCmps2);

					if (gap < MinGapCm * 0.5f)
					{
						TTCBrake = 1.f;
					}
					else if (RequiredDecelCmps2 > ComfortCmps2 * 0.8f)
					{
						TTCBrake = FMath::Clamp(1.25f * RequiredDecelCmps2 / FMath::Max(100.f, PedalFullBrakeDecelCmps2), 0.3f, 1.f);
					}
					else
					{
						bTTCDanger = false;
					}
				}

				if (bTTCDanger)
				{
					bEmergencyBrake = true;
					Diag.bEmergencyBrake = true;
					Diag.PedalPath = 1;
					MoveComp->SetThrottleInput(0.f);
					MoveComp->SetBrakeInput(TTCBrake);
					if (bUseFeedforwardPedalController)
					{
						LastPedalCmd = -TTCBrake;
						LastPedalCmdFrame = GFrameCounter;
						PedalIntegralCmps2 = FMath::Min(PedalIntegralCmps2, 0.f);
					}

					if (UWorld* World = GetWorld())
					{
						if (UGameInstance* GI = World->GetGameInstance())
						{
							if (UTrafficMetricsSubsystem* Metrics =
								GI->GetSubsystem<UTrafficMetricsSubsystem>())
							{
								const float MetricsNow = Metrics->GetSimTimeSeconds();

								if ((MetricsNow - LastEmergencyBrakeEventTime) >= SafetyEventCooldownSec)
								{
									Metrics->NotifySafetyEvent(this, ETrafficSafetyEventType::EmergencyBrake, ttc, TEXT("Frenazo de emergencia por TTC/gap"), Cast<ATrafficCar>(VehicleLeader), SplineActor);
									LastEmergencyBrakeEventTime = MetricsNow;
								}
							}
						}
					}
				}
			}
		}
	}

	bool bForceMergeYieldBrake = false;
	bool bCooperativeBrake = false;

	
	const bool bForcedMergePossible =
		(SplineActor && SplineActor->bIsForcedMergeLane && SplineActor->MergeTargetLane != nullptr);

	// Incorporacion en curva o corta: ceda el paso en el final del carril, sin ir a la par.
	// Tambien cualquiera que se haya quedado parado al final sin haber podido meterse en marcha.
	// Modelo unico de incorporacion (TrafficCar_Merge.cpp); el de abajo queda para comparar (traffic.Merge.Nuevo 0).
	const bool bNewMerge = bForcedMergePossible && IsNewMergeModel();
	if (bNewMerge)
	{
		UpdateMerge(DeltaTime);
	}
	const bool bYieldMerge = !bNewMerge && bForcedMergePossible && (IsYieldMergeLane() || (LaneChangeState != ELaneChangeState::Changing && GetForwardSpeedCmps() < 200.f
		&& SplineActor->Spline->GetSplineLength() - GetCachedDistanceAlongSpline(SplineActor->Spline) < 700.f));
	if (bYieldMerge && SplineActor->Spline)
	{
		LaneChangeState = ELaneChangeState::None;
		const float ToEnd = YieldMergeStopS - GetCachedDistanceAlongSpline(SplineActor->Spline);
		if (ToEnd < 500.f && GetCachedDistanceAlongSpline(SplineActor->MergeTargetLane->Spline) > 100.f && IsYieldMergeClear())
		{
			ASplineRoad* Target = SplineActor->MergeTargetLane;
			const float S = GetCachedDistanceAlongSpline(Target->Spline);
			CommitRoadTransitionExplicitS(Target, FMath::Min(S + 200.f, Target->Spline->GetSplineLength()));
		}
	}

	const bool bIntersectionProtected =
		IsApproachingIntersection() ||
		bHasActiveIntersectionOccupancy ||
		(SplineActor && SplineActor->bIsIntersectionExit) ||
		(IntersectionDriveState == EIntersectionDriveState::WaitingPermission) ||
		(IntersectionDriveState == EIntersectionDriveState::Entering) ||
		(IntersectionDriveState == EIntersectionDriveState::Crossing) ||
		(IntersectionDriveState == EIntersectionDriveState::Leaving);

	const bool bAllowNormalLaneChange =
		bEnableLaneChange &&
		!bIntersectionProtected &&
		!bMandatoryObstacleAvoidance;

	// Autovia: decision MOBIL con normas interurbanas (TrafficCar_Highway.cpp) en lugar de la logica urbana.
	const bool bHighwayRules = bAllowNormalLaneChange && IsOnHighwayRules();
	if (bHighwayRules)
	{
		UpdateHighwayLaneChange(DeltaTime);
	}
	else
	{
		HighwayIntentLane = nullptr;
	}

	if (!bYieldMerge && !bNewMerge && (bAllowNormalLaneChange || (bForcedMergePossible && !bIntersectionProtected)))
	{
		/*if (LaneChangeCooldown > 0.f)
		{
			LaneChangeCooldown -= DeltaTime;
			if (LaneChangeCooldown <= 0.f && LaneChangeState == ELaneChangeState::Cooldown)
			{
				LaneChangeState = ELaneChangeState::None;
			}
		}*/

		LaneChangeEvalTimer -= DeltaTime;

		if ((LaneChangeState == ELaneChangeState::None || LaneChangeState == ELaneChangeState::WaitingMerge) &&
			LaneChangeEvalTimer <= 0.f)
		{
			float MergeDistToEnd = 0.f;
			ASplineRoad* MergeTargetLane = nullptr;
			const bool bNearForcedMergeNow = IsApproachingForcedMerge(MergeDistToEnd, MergeTargetLane);

			LaneChangeEvalTimer = bNearForcedMergeNow
				? FMath::FRandRange(ForcedMergeEvalMinSec, ForcedMergeEvalMaxSec)
				: FMath::FRandRange(NormalLaneEvalMinSec, NormalLaneEvalMaxSec);

			bool bHandledByForcedMerge = false;

			// Autovia: aprovechar el carril de aceleracion para coger la velocidad de la via antes de buscar hueco
			// (antes se incorporaban nada mas empezar, a ~30 km/h, delante de coches a 100).
			if (bNearForcedMergeNow && ShouldDelayHighwayMerge(MergeTargetLane, MergeDistToEnd))
			{
				bHandledByForcedMerge = true;
				if (LaneChangeState == ELaneChangeState::WaitingMerge)
				{
					LaneChangeState = ELaneChangeState::None;
				}
			}
			else if (bNearForcedMergeNow)
			{
				bHandledByForcedMerge = true;

				float MergeTargetS = -1.f;
				ATrafficCar* BlockingCar = nullptr;

				const bool bShouldYield = ShouldYieldAtMerge(MergeTargetLane, MergeTargetS, BlockingCar);

				if (bShouldYield)
				{
					LaneChangeState = ELaneChangeState::WaitingMerge;
					NotifyLaneActivity();
					MergeConflictCar = BlockingCar;
					bMergeReservationGranted = false;
					ReservedMergeTargetS = -1.f;
					bOwnsMergeSlot = false;
					MergeSlotAcquireTime = -BIG_NUMBER;
				}
				else
				{
					float Gain_ms = 0.f;
					bool bSF = false, bSB = false, bBC = false;
					float tF = 0.f, tB = 0.f;

					const bool bCanMergeNow =
						IsMergeClearBehind(MergeTargetLane)
						&& IsSafeAndUseful(MergeTargetLane, Gain_ms, MergeTargetS, &bSF, &bSB, &bBC, &tF, &tB);

					if (bCanMergeNow)
					{
						MergeConflictCar = nullptr;
						bMergeReservationGranted = true;
						NotifyLaneActivity();
						ReservedMergeTargetS = MergeTargetS;
						bOwnsMergeSlot = true;
						NotifyLaneActivity();
						MergeSlotAcquireTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

						CommitLaneChange(MergeTargetLane, MergeTargetS);
					}
					else
					{
						LaneChangeState = ELaneChangeState::WaitingMerge;
						NotifyLaneActivity();
						MergeConflictCar = nullptr;
						bMergeReservationGranted = false;
						ReservedMergeTargetS = -1.f;
						bOwnsMergeSlot = false;
						MergeSlotAcquireTime = -BIG_NUMBER;
					}
				}
			}
			else
			{
				if (LaneChangeState == ELaneChangeState::WaitingMerge)
				{
					LaneChangeState = ELaneChangeState::None;
				}

				MergeConflictCar = nullptr;
				bMergeReservationGranted = false;
				ReservedMergeTargetS = -1.f;
				bOwnsMergeSlot = false;
				MergeSlotAcquireTime = -BIG_NUMBER;
			}

			const bool bNearMergeZone = IsNearAnyMergeZone(1800.f);
			const bool bCurrentLaneForcedMerge = (SplineActor && SplineActor->bIsForcedMergeLane);

			if (!bHandledByForcedMerge &&
				LaneChangeState == ELaneChangeState::None &&
				bAllowNormalLaneChange &&
				!bHighwayRules &&
				!bNearMergeZone &&
				!bCurrentLaneForcedMerge &&
				!bCooperatingAtMerge)
			{
				// Plan de glorieta: pasarse al carril que lleva al acceso previsto (solo con hueco) o, si ya se va bien,
				// no cambiarse por gusto.
				ASplineRoad* RbLane = nullptr;
				bool bRbHold = false;
				if (GetRoundaboutPlanLaneChange(RbLane, bRbHold) && RbLane)
				{
					float Gain_ms = 0.f;
					float S_Target = -1.f;
					bool bSF = false, bSB = false, bBC = false;
					float tF = 0.f, tB = 0.f;
					IsSafeAndUseful(RbLane, Gain_ms, S_Target, &bSF, &bSB, &bBC, &tF, &tB);
					if (bSF && bSB && bBC && S_Target >= 0.f)
					{
						CommitLaneChange(RbLane, S_Target);
					}
				}
				else if (!bRbHold)
				{
					ASplineRoad* ReturnLane = nullptr;
					const bool bWantsReturn = ShouldReturnToPreferredLane(ReturnLane);
					const bool bForceReturn = ShouldForceReturnToPreferredLane();

					if (bForceReturn && !ReturnLane)
					{
						ReturnLane = PreferredCruiseLane;
					}

					if ((bWantsReturn || bForceReturn) && ReturnLane)
					{
						float Gain_ms = 0.f;
						float S_Target = -1.f;
						bool bSF = false;
						bool bSB = false;
						bool bBC = false;
						float tF = 0.f;
						float tB = 0.f;

						IsSafeAndUseful(ReturnLane, Gain_ms, S_Target, &bSF, &bSB, &bBC, &tF, &tB);

						const bool bSafeReturn =
							bSF && bSB && bBC &&
							(tF > (T_Front + 0.20f)) &&
							(tB > (T_Back + 0.15f));

						const bool bNormalReturnAcceptable =
							Gain_ms >= -FMath::Max(ReturnGainThreshold_ms, 1.0f);

						const bool bForcedReturnAcceptable =
							bForceReturn &&
							Gain_ms >= -FMath::Max(ForcedReturnAllowedNegativeGain_ms, 1.0f);

						if (bSafeReturn && (bNormalReturnAcceptable || bForcedReturnAcceptable))
						{
							CommitLaneChange(ReturnLane, S_Target);
						}
					}
					else if (ShouldConsiderLaneChange())
					{
						ASplineRoad* Candidates[2] = {
							(SplineActor ? SplineActor->LeftParallel : nullptr),
							(SplineActor ? SplineActor->RightParallel : nullptr)
						};

						ASplineRoad* Best = nullptr;
						float BestGain = 0.f;
						float BestS = -1.f;

						for (ASplineRoad* Cand : Candidates)
						{
							if (!Cand || !Cand->VehicleList || !Cand->Spline)
							{
								continue;
							}

							if (!IsLaneChangeCandidateAllowed(Cand))
							{
								continue;
							}

							float Gain_ms = 0.f;
							float S_Target = -1.f;
							bool bSF = false, bSB = false, bBC = false;
							float tF = 0.f, tB = 0.f;

							const bool bUsefulAndSafe =
								IsSafeAndUseful(Cand, Gain_ms, S_Target, &bSF, &bSB, &bBC, &tF, &tB);

							if (bUsefulAndSafe)
							{
								const bool bCandidateIsPreferredLane = (Cand == PreferredCruiseLane);
								const float RequiredGain =
									bCandidateIsPreferredLane
									? UsefulGain_ms
									: (UsefulGain_ms + NormalExtraUsefulGain_ms);

								if (Gain_ms >= RequiredGain)
								{
									if (!Best || Gain_ms > BestGain)
									{
										Best = Cand;
										BestGain = Gain_ms;
										BestS = S_Target;
									}
								}
							}
						}

						if (Best)
						{
							CommitLaneChange(Best, BestS);
						}
					}
				}
			}
		}

		// En autovia no se frena hasta parar donde se este: ComputeHighwayMergeCapCmps ajusta la velocidad para meterse
		// detras del de al lado y el fin de carril lo para al final si no hay hueco.
		// En ciudad igual: frenar donde se estuviera dejaba a los coches parados al principio del carril, que es donde peor
		// se ve el hueco. Solo se frena del todo al final.
		if (LaneChangeState == ELaneChangeState::WaitingMerge && !IsHighwayMergeLane() && SplineActor && SplineActor->Spline
			&& SplineActor->Spline->GetSplineLength() - GetCachedDistanceAlongSpline(SplineActor->Spline) < MergeEndStopMarginCm + 150.f)
		{
			bForceMergeYieldBrake = true;
			Diag.bMergeYieldBrake = true;
		}
	}
	else
	{
		if (bIntersectionProtected)
		{
			LaneChangeState = ELaneChangeState::None;
			PendingTargetLane = nullptr;
			PendingTargetS = -1.f;
			MergeConflictCar = nullptr;
			bMergeReservationGranted = false;
			ReservedMergeTargetS = -1.f;
			bOwnsMergeSlot = false;
			MergeSlotAcquireTime = -BIG_NUMBER;
		}
	}

	if (bCooperatingAtMerge && LaneChangeState == ELaneChangeState::None)
	{
		bCooperativeBrake = true;
	}

	if (MoveComp && !bEndStopActive)
	{
		MoveComp->SetHandbrakeInput(false);
	}

	Diag.bTickEarlyExit = false;

	if (!bEmergencyBrake)
	{
		if (bForceMergeYieldBrake)
		{
			Diag.PedalPath = 2;
			MoveComp->SetThrottleInput(0.f);
			MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), MergeYieldBrakeStrength));
		}
		else if (bCooperatingAtMerge)
		{
			Diag.PedalPath = 3;
			const bool bInRoundaboutZone =
				SplineActor &&
				(SplineActor->bIsRoundaboutApproach ||
				 SplineActor->bIsRoundaboutRing ||
				 SplineActor->bIsRoundaboutExit);

			const float EffectiveHeadroomKmh =
				LaneLimitKmh <= 10.f
				? 0.f
				: ((bInRoundaboutZone) ? 0.5f : HeadroomKmh);

			const float headroom_cmps = KmhToCmps(EffectiveHeadroomKmh);

			if (curr_cmps < target_cmps + headroom_cmps)
			{
				const float err_kmh = CmpsToKmh(target_cmps + headroom_cmps - curr_cmps);
				const float th = FMath::Clamp(AccelGain * err_kmh, 0.f, 0.35f);
				MoveComp->SetThrottleInput(th);
				MoveComp->SetBrakeInput(FMath::Max(0.f, MoveComp->GetBrakeInput() - CooperativeBrakeReleasePerTick));
			}
			else
			{
				MoveComp->SetThrottleInput(0.f);

				const float SoftBrake =
					FMath::Clamp(CoopBrakeStrength, 0.f, 0.025f);

				if (curr_cmps > KmhToCmps(18.f))
				{
					MoveComp->SetBrakeInput(
						FMath::Min(
							FMath::Max(MoveComp->GetBrakeInput(), SoftBrake),
							0.025f
						)
					);
				}
				else
				{
					MoveComp->SetBrakeInput(0.f);
				}
			}
		}
		else
		{
			const bool bInRoundaboutZone =
				SplineActor &&
				(SplineActor->bIsRoundaboutApproach ||
				 SplineActor->bIsRoundaboutRing ||
				 SplineActor->bIsRoundaboutExit);

			const float EffectiveHeadroomKmh =
				LaneLimitKmh <= 10.f
				? 0.f
				: ((bInRoundaboutZone) ? 0.5f : HeadroomKmh);

			const float headroom_cmps = KmhToCmps(EffectiveHeadroomKmh);

			Diag.PedalPath = 4;
			if (bUseFeedforwardPedalController)
			{
				ApplyFeedforwardPedals(target_cmps, curr_cmps, DeltaTime);
			}
			else if (curr_cmps < target_cmps + headroom_cmps)
			{
				const float err_kmh = CmpsToKmh(target_cmps + headroom_cmps - curr_cmps);
				// Integral: acumula mientras va por debajo del objetivo y se descarga deprisa si se pasa (ver ThrottleIntegralGain).
				const float ErrTrueKmh = CmpsToKmh(target_cmps - curr_cmps);
				const float Rate = ErrTrueKmh > 0.f ? ThrottleIntegralGain : 3.f * ThrottleIntegralGain;
				ThrottleIntegral = curr_cmps < 100.f ? 0.f : FMath::Clamp(ThrottleIntegral + Rate * ErrTrueKmh * DeltaTime, 0.f, 0.5f);
				const float th = FMath::Clamp(AccelGain * err_kmh + ThrottleIntegral, 0.f, 1.f);
				MoveComp->SetThrottleInput(th);
				MoveComp->SetBrakeInput(FMath::Max(0.f, MoveComp->GetBrakeInput() - BrakeReleasePerTick));
			}
			else
			{
				MoveComp->SetThrottleInput(0.f);
				ThrottleIntegral = FMath::Max(0.f, ThrottleIntegral - 0.5f * DeltaTime);

				const float OverspeedCmps = curr_cmps - (target_cmps + headroom_cmps);
				if (OverspeedCmps > 0.f)
				{
					const float BrakeNeed = FMath::Clamp(OverspeedCmps / 400.f, 0.f, 0.65f);
					MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), BrakeNeed));
				}
			}

			// Freno anticipado: si el objetivo esta bajando (frenada hacia una linea, un lider, una curva), frenar ya
			// con la deceleracion que pide el perfil mas una correccion por el exceso real (sin el margen de
			// "headroom", que solo sirve para no alternar acelerador y freno a velocidad constante).
			{
				// Mientras el objetivo baja no se acelera (antes alternaba freno y acelerador: frenada a escalones) y el
				// freno se modula de forma continua alrededor del perfil; solo si va claramente por debajo del
				// objetivo se deja actuar al acelerador.
				const float TargetDropCmps2 = FMath::Min(PedalPlanDropCmps2, 1200.f);
				if (TargetDropCmps2 > 50.f && curr_cmps > PedalPlanCmps - 150.f)
				{
					const float FeedForward = FMath::Clamp(TargetDropCmps2 / 900.f, 0.f, 0.8f);
					const float Feedback = FMath::Clamp((curr_cmps - PedalPlanCmps) / 300.f, -0.3f, 0.5f);
					MoveComp->SetThrottleInput(0.f);
					MoveComp->SetBrakeInput(FMath::Clamp(FeedForward + Feedback, 0.f, 1.f));
				}
			}

			if (TargetSpeedKmh <= 1.f)
			{
				const bool bNeedHardStop = bEndStopActive || bManagedIntersectionStop ||	bRoundaboutHardStopZone || bObstacleStopZone;
				const float StopBrake = bNeedHardStop ? 0.75f : 0.35f;

				MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), StopBrake));
				Diag.PedalPath = 5;
				if (bUseFeedforwardPedalController)
				{
					MoveComp->SetThrottleInput(0.f);
					LastPedalCmd = -MoveComp->GetBrakeInput();
					PedalIntegralCmps2 = 0.f;
				}
			}
		}
	}

	// Marchas: parado a primera; en marcha, la IA cambia segun rpm y pie (FTrafficPhysicsTuning::bAIShiftSchedule).
	UpdateAIGearbox(GetWorld() ? GetWorld()->GetDeltaSeconds() : 0.f);
	// Agarre de frenada al pisar fuerte el freno (FTrafficPhysicsTuning::BrakingTireMu).
	UpdateBrakingGrip();

	Diag.BrakeOut = MoveComp ? MoveComp->GetBrakeInput() : 0.f;

	if (bDebugSpeedText && GetWorld())
	{
		const float CurrentKmh = GetForwardSpeedKmh();

		const float DebugLaneLimitKmh =
			(SplineActor && SplineActor->bOverrideSpeedLimit)
			? GetCurrentLaneSpeedLimitKmh()
			: SpeedLimitKmh;

		const FString Msg = FString::Printf(
			TEXT("%.1f km/h | Target %.1f | Limit %.1f | Lane %s"),
			CurrentKmh,
			TargetSpeedKmh,
			DebugLaneLimitKmh,
			*GetNameSafe(SplineActor)
		);

		DrawDebugString(
			GetWorld(),
			GetActorLocation() + FVector(0.f, 0.f, 180.f),
			Msg,
			nullptr,
			FColor::White,
			0.f,
			true
		);
	}

	/*UpdateTrafficMetrics(DeltaTime);
	UpdateTrafficSafetyMetrics(DeltaTime);*/

	if (bUseSplitTickLogic)
	{
		MetricsLogicTimer -= DeltaTime;
		if (MetricsLogicTimer <= 0.f)
		{
			const float MetricsDelta = MetricsLogicIntervalSec;

			MetricsLogicTimer =
				MetricsLogicIntervalSec +
				FMath::FRandRange(0.f, MetricsLogicIntervalSec * 0.35f);

			UpdateSlowMetricsLogic(MetricsDelta);
		}
	}
	else
	{
		UpdateSlowMetricsLogic(DeltaTime);
	}
}

void ATrafficCar::UpdateSlowObstacleLogic(float DeltaTime)
{
    bHasObstacleAhead = false;
    bMandatoryObstacleAvoidance = false;
    DistanceToObstacleCm = BIG_NUMBER;

    float ObstacleDistCm = BIG_NUMBER;
    float ObstacleStopDistCm = BIG_NUMBER;

    float ClosureDistCm = BIG_NUMBER;
    float ClosureStopDistCm = BIG_NUMBER;

    const bool bHasPhysicalObstacle =
        FindObstacleAhead(ObstacleDistCm, ObstacleStopDistCm);

    const bool bHasLaneClosure =
        FindLaneClosureAhead(ClosureDistCm, ClosureStopDistCm);

    if (bHasPhysicalObstacle || bHasLaneClosure)
    {
        const bool bUseLaneClosure =
            bHasLaneClosure &&
            (!bHasPhysicalObstacle || ClosureDistCm < ObstacleDistCm);

        if (bUseLaneClosure)
        {
            ObstacleDistCm = ClosureDistCm;
            ObstacleStopDistCm = ClosureStopDistCm;
        }

        bHasObstacleAhead = true;
        DistanceToObstacleCm = ObstacleDistCm;

        bMandatoryObstacleAvoidance =
            ObstacleDistCm <= ObstacleMandatoryAvoidanceDistanceCm;

        ObstacleQueueIndex = GetObstacleQueueIndex(ObstacleDistCm);

        if (bMandatoryObstacleAvoidance)
        {
            LaneChangeEvalTimer = FMath::Min(
                LaneChangeEvalTimer,
                FMath::Max(0.01f, ObstacleRetryIntervalSec)
            );
        }

        if (ObstacleAvoidanceFirstSeenTime <= -BIG_NUMBER * 0.5f)
        {
            ObstacleAvoidanceFirstSeenTime =
                GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
        }

        if (CanAttemptObstacleLaneChange(ObstacleDistCm))
        {
            TryAvoidObstacleByLaneChange(ObstacleDistCm);
        }
    }
    else
    {
        ObstacleAvoidanceFirstSeenTime = -BIG_NUMBER;
        ObstacleQueueIndex = INDEX_NONE;
    }
}

void ATrafficCar::UpdateSlowIntersectionAndRoundaboutLogic(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, UpdateSlowIntersectionAndRoundaboutLogic);
    UpdateIntersectionControllerBinding();
    UpdateIntersectionState();

    UpdateRoundaboutControllerBinding();
    UpdateRoundaboutState();

    if (bHasActiveIntersectionOccupancy &&
        SplineActor &&
        SplineActor->bIsIntersectionExit &&
        SplineActor->Spline)
    {
        const float ExitS =
            GetCachedDistanceAlongSpline(SplineActor->Spline);

        if (ExitS >= IntersectionExitReleaseCm)
        {
            if (ActiveIntersectionController)
            {
                ActiveIntersectionController->NotifyVehicleExited(this);
            }

            bHasActiveIntersectionOccupancy = false;
            IntersectionDriveState = EIntersectionDriveState::None;
            DesiredExitRoad = nullptr;
            PlannedNextRoad = nullptr;
            PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
            bIntersectionRouteLocked = false;
        }
    }

    // La ruta (por donde sale del cruce) se decide al entrar en el acceso, no a 18 m: con ella se frena hacia la
    // velocidad de giro con margen. Antes el que giraba a la izquierda desde la principal llegaba a 49 km/h, no
    // podia frenar, entraba en el giro sin permiso y acababa en el carril contrario de la secundaria.
    if (IsApproachingIntersection() || (SplineActor && SplineActor->bIsIntersectionApproach))
    {
        UpdatePlannedIntersectionRoute();
    }
    else if (SplineActor &&
             !SplineActor->bIsIntersectionApproach &&
             !bHasActiveIntersectionOccupancy)
    {
        PlannedNextRoad = nullptr;
        PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
        DesiredExitRoad = nullptr;
        bIntersectionRouteLocked = false;
    }
}

void ATrafficCar::UpdateSlowMetricsLogic(float DeltaTime)
{
    UpdateTrafficMetrics(DeltaTime);
    UpdateTrafficSafetyMetrics(DeltaTime);
}

// ================= Helpers expuestos a BP =================

float ATrafficCar::GetForwardSpeedKmh() const
{
	return MoveComp ? GetForwardSpeedCmps() * 0.036f : 0.0f;
}

float ATrafficCar::GetForwardSpeedMs() const
{
	return MoveComp ? GetForwardSpeedCmps() / 100.f : 0.0f;
}

ASplineRoad* ATrafficCar::FindNearestSpline(const TArray<ASplineRoad*>& SplineActors)
{
	if (SplineActors.Num() == 0) return nullptr;

	float MinDistance = 0.f;
	ASplineRoad* NearestSpline = nullptr;

	for (ASplineRoad* CurrentSpline : SplineActors)
	{
		if (!CurrentSpline) continue;
		USplineComponent* Spline = CurrentSpline->FindComponentByClass<USplineComponent>();
		if (!Spline) continue;

		const FVector NearestPointWorld = Spline->FindLocationClosestToWorldLocation(GetActorLocation(), ESplineCoordinateSpace::World);
		const float Distance = FVector::Dist(NearestPointWorld, GetActorLocation());

		if (!NearestSpline || Distance < MinDistance)
		{
			NearestSpline = CurrentSpline;
			MinDistance = Distance;
		}
	}
	return NearestSpline;
}

float ATrafficCar::ComputeSafeSpeed_Cmps(const ASplineRoad* SplineRoad) const
{
	if (!SplineRoad || !MoveComp) return 0.f;
	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline) return 0.f;

	const float speed_cmps = FMath::Max(0.f, GetForwardSpeedCmps());

	float lookTime = FMath::GetMappedRangeValueClamped(FVector2D(0.f, 120.f), FVector2D(MinLookTime, MaxLookTime), GetForwardSpeedKmh());
	float lookDist = FMath::Clamp(speed_cmps * lookTime, MinLookDistCm, FMath::Max(MaxLookDistCm, speed_cmps * 0.85f));

	const float s = GetCachedDistanceAlongSpline(Spline);
	const float len = Spline->GetSplineLength();
	const float ds = 200.f;
	const bool bLoop = SplineRoad->VehicleList && SplineRoad->VehicleList->bLoopLane;
	if (len < 2.f * ds + 1.f)
	{
		return BIG_NUMBER;
	}

	// Los tres puntos tienen que caer dentro del carril (o dar la vuelta en un carril en bucle). Antes, cerca del
	// final, el tercero se recortaba al final, la direccion salia nula y se leia un giro de 90 grados en 2 m:
	// ~10 km/h al final de cada acceso y en el punto de cierre del anillo de la glorieta.
	float s1 = s + lookDist;
	if (!bLoop)
	{
		s1 = FMath::Clamp(s1, ds, len - ds);
	}
	auto At = [&](float S)
	{
		if (bLoop)
		{
			S = FMath::Fmod(S, len);
			if (S < 0.f) S += len;
		}
		return Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
	};

	const FVector P0 = At(s1 - ds);
	const FVector P1 = At(s1);
	const FVector P2 = At(s1 + ds);

	const FVector D0 = (P1 - P0).GetSafeNormal();
	const FVector D1 = (P2 - P1).GetSafeNormal();
	if (D0.IsNearlyZero() || D1.IsNearlyZero())
	{
		return BIG_NUMBER;
	}
	const float cosang = FMath::Clamp(FVector::DotProduct(D0, D1), -1.f, 1.f);
	const float deltaRad = FMath::Acos(cosang);
	const float curvature = deltaRad / (2.f * ds);
	const float R = (curvature > KINDA_SMALL_NUMBER) ? 1.f / curvature : 1e9f;

	const float aLat = FMath::Max(50.f, ALatMax_Cmps2 * GetDriverCurveLatFactor());
	const float SpeedCmps = FMath::Sqrt(aLat * R);
	return SpeedCmps;
}

float ATrafficCar::CalculateSteeringInput(const ASplineRoad* SplineRoad)
{
	if (!SplineRoad || !MoveComp) return 0.f;
	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline) return 0.f;

	const float SpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());
	const float SpeedKmh = GetForwardSpeedKmh();
	const float lookTime = ComputeLookTimeFromSpeedKmh(SpeedKmh, MinLookTime, MaxLookTime);

	// Distancia de mira: MaxLookDistCm (12 m) esta pensado para ciudad. A velocidad de autovia se mira ~0,85 s por
	// delante: con 12 m a 120 km/h un desvio de 0,6 m en curva se leia como un giro de R = 110 m y el tope de velocidad
	// por giro (PursuitTurnLateralAccelCmps2) dejaba a todos a ~64 km/h. Hasta ~50 km/h no cambia nada.
	float Ld = FMath::Clamp(SpeedCmps * lookTime, MinLookDistCm, FMath::Max(MaxLookDistCm, SpeedCmps * 0.85f));

	FVector P_center;
	FVector P_look_center;
	FVector RightS;

	if (LaneChangeState == ELaneChangeState::Changing && PreviousSpline && PreviousSpline->Spline && PendingTargetLane && PendingTargetLane->Spline)
	{
		Ld *= 1.1f;

		/*const float elapsed = GetWorld()->GetTimeSeconds() - LaneChangeStartTime;
		const float RawProgress = FMath::Clamp(elapsed / FMath::Max(0.1f, LaneChangeDuration), 0.f, 1.f);

		LaneChangeProgress = FMath::InterpEaseInOut(0.f, 1.f, RawProgress, 1.2f);*/

		const bool bForcedMergeChange =
			PreviousSpline &&
			PreviousSpline->bIsForcedMergeLane &&
			PendingTargetLane &&
			PreviousSpline->MergeTargetLane == PendingTargetLane;

		const float ActiveLaneChangeDuration = ActiveLaneChangeDurationSec;

		const float elapsed = GetWorld()->GetTimeSeconds() - LaneChangeStartTime;
		const float RawProgress = FMath::Clamp(elapsed / FMath::Max(0.1f, ActiveLaneChangeDuration), 0.f, 1.f);

		LaneChangeProgress = bForcedMergeChange
			? RawProgress
			: FMath::InterpEaseInOut(0.f, 1.f, RawProgress, 1.2f);

		USplineComponent* OldSpline = PreviousSpline->Spline;
		USplineComponent* NewSpline = PendingTargetLane->Spline;

		const float s_old = GetCachedDistanceAlongSpline(OldSpline);

		const float s_new_now = GetCachedDistanceAlongSpline(NewSpline);

		const float LaneChangeForwardBiasCm =
			bCurrentLaneChangeByObstacle
			? 260.f
			: 180.f;

		const float s_new =
			FMath::Clamp(
				s_new_now + LaneChangeForwardBiasCm,
				0.f,
				NewSpline->GetSplineLength()
			);

		// Un carril puede acabarse a mitad de la maniobra: pasado su final se mira en el carril que lo continua (el que
		// sale mas recto) y, si no lo hay (incorporacion), en la prolongacion recta. Recortado al final, el punto de mira
		// quedaba a la altura del coche o detras: frenazo y volante a tope. Los coches se atravesaban tras las
		// incorporaciones (Eje70D_M4 y M5) o acababan contra la mediana (cambio de Eje70D_M1 a M0 al final del tramo).
		const FVector OldLoc = GetActorLocation();
		const auto PointOnOrBeyond = [&OldLoc, bForcedMergeChange](const ASplineRoad* Road, float S, float SNow) -> FVector
		{
			const USplineComponent* Sp = Road->Spline;
			const float Len = Sp->GetSplineLength();
			const FVector End = Sp->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World);
			const FVector Dir = Sp->GetDirectionAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World);
			const float Past = SNow >= Len - 1.f ? FMath::Max(0.f, (float)FVector::DotProduct(OldLoc - End, Dir)) : 0.f;
			const float Beyond = S + Past - Len;
			if (Beyond > 0.f && !Sp->IsClosedLoop())
			{
				const USplineComponent* Best = nullptr;
				float BestDot = 0.8f;
				for (const ASplineRoad* Next : Road->NextRoads)
				{
					if (!Next || !Next->Spline || Next->Spline->IsClosedLoop()
						|| FVector::DistSquared(Next->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World), End) > FMath::Square(300.f))
					{
						continue;
					}
					// La direccion un poco mas adelante: todas las salidas de un carril arrancan casi iguales.
					const FVector P = Next->Spline->GetLocationAtDistanceAlongSpline(
						FMath::Min(1500.f, Next->Spline->GetSplineLength()), ESplineCoordinateSpace::World);
					const float Dot = FVector::DotProduct((P - End).GetSafeNormal(), Dir);
					if (Dot > BestDot)
					{
						BestDot = Dot;
						Best = Next->Spline;
					}
				}
				if (Best && Beyond <= Best->GetSplineLength())
				{
					return Best->GetLocationAtDistanceAlongSpline(Beyond, ESplineCoordinateSpace::World);
				}
				if (Best)
				{
					return End + Dir * Beyond;
				}
			}
			return bForcedMergeChange && Beyond > 0.f && !Sp->IsClosedLoop()
				? End + Dir * Beyond
				: Sp->GetLocationAtDistanceAlongSpline(FMath::Clamp(S, 0.f, Len), ESplineCoordinateSpace::World);
		};

		const FVector P_old_center = PointOnOrBeyond(PreviousSpline, s_old, s_old);
		const FVector P_new_center = NewSpline->GetLocationAtDistanceAlongSpline(s_new, ESplineCoordinateSpace::World);
		P_center = FMath::Lerp(P_old_center, P_new_center, LaneChangeProgress);

		const FVector P_old_look = PointOnOrBeyond(PreviousSpline, s_old + Ld, s_old);
		const FVector P_new_look = PointOnOrBeyond(PendingTargetLane, s_new + Ld, s_new_now);

		P_look_center = FMath::Lerp(P_old_look, P_new_look, LaneChangeProgress);

		const FRotator rot_old = OldSpline->GetRotationAtDistanceAlongSpline(s_old, ESplineCoordinateSpace::World);
		const FRotator rot_new = NewSpline->GetRotationAtDistanceAlongSpline(s_new, ESplineCoordinateSpace::World);
		const FRotator rot_lerp = FMath::Lerp(rot_old, rot_new, LaneChangeProgress);
		RightS = UKismetMathLibrary::GetRightVector(rot_lerp);

		if (LaneChangeProgress >= 1.0f)
		{
			LaneChangeProgress = 1.0f;
			FinalizeLaneChange();
		}
	}
	else
	{
		const float s = GetCachedDistanceAlongSpline(Spline);
		const float len = Spline->GetSplineLength();
		const float distToEnd = FMath::Max(0.f, len - s);

		const FRotator SRot = Spline->GetRotationAtDistanceAlongSpline(s, ESplineCoordinateSpace::World);
		RightS = UKismetMathLibrary::GetRightVector(SRot);

		P_center = Spline->GetLocationAtDistanceAlongSpline(s, ESplineCoordinateSpace::World) + RightS * LaneCenterOffsetCm;

		// En un anillo (spline cerrado) el punto de mira da la vuelta: recortado al final, justo antes del punto de union
		// el coche miraba a 1-2 m y giraba en seco. Tras pasarse del interior al exterior alli, cruzaba el anillo y se
		// quedaba 3 m por fuera, encima de los accesos de Eje104 (Eje101, s=0 de anillo0; bloqueo total, 2026-12-06).
		const float LookS = Spline->IsClosedLoop() && len > 1.f ? FMath::Fmod(s + Ld, len) : FMath::Clamp(s + Ld, 0.f, len);
		const FVector P_look_curr = Spline->GetLocationAtDistanceAlongSpline(
			LookS,
			ESplineCoordinateSpace::World) + RightS * LaneCenterOffsetCm;

		bool bUsedSpecialLookPoint = false;

		// Preview específico para salida de rotonda.
		// Si estoy en el anillo y mi salida está cerca, empiezo a mirar hacia dentro
		// de la spline de salida ANTES de hacer el cambio lógico de spline.
		if (SplineActor && SplineActor->bIsRoundaboutRing && DesiredRoundaboutExitRoad && DesiredRoundaboutExitRoad->Spline)
		{
			float DistToExit = BIG_NUMBER;
			float ExitS = -1.f;

			if (GetRoundaboutDistanceToDesiredExit(DistToExit, ExitS) && DistToExit <= RoundaboutExitSteerStartCm)
			{
				float ExitGap = BIG_NUMBER;
				const bool bExitBlocked = IsDesiredRoundaboutExitBlocked(ExitGap);

				// Si la salida está bloqueada, no miro hacia la salida.
				// Sigo mirando el anillo para dar otra vuelta.
				bool bHasExitReservation = false;

				if (!bExitBlocked && ActiveRoundaboutController && DesiredRoundaboutExitRoad)
				{
					bHasExitReservation = ActiveRoundaboutController->HasExitReservation(this, DesiredRoundaboutExitRoad) ||
						ActiveRoundaboutController->TryAcquireExitReservation(this, DesiredRoundaboutExitRoad);
				}

				if (!bExitBlocked && bHasExitReservation)
				{
					const float ExitLen = DesiredRoundaboutExitRoad->Spline->GetSplineLength();
					const float PreviewS = FMath::Clamp(RoundaboutExitSteerPreviewCm, 50.f, FMath::Max(50.f, ExitLen));
					const FVector ExitLookPoint = DesiredRoundaboutExitRoad->Spline->GetLocationAtDistanceAlongSpline( PreviewS, ESplineCoordinateSpace::World);
					float Alpha = 1.f - FMath::Clamp(DistToExit / FMath::Max(1.f, RoundaboutExitSteerStartCm), 0.f, 1.f);

					Alpha = FMath::InterpEaseInOut(0.f, 1.f, Alpha, 1.35f);

					P_look_center = FMath::Lerp(P_look_curr, ExitLookPoint, Alpha);
					bUsedSpecialLookPoint = true;
				}
			}
		}

		if (!bUsedSpecialLookPoint &&
			(IsIntersectionTurnActive() ||
			 ((IsApproachingIntersection() || bHasActiveIntersectionOccupancy) &&
			  PlannedNextRoad &&
			  PlannedNextRoad->Spline)))
		{
			FVector PathLookPoint = FVector::ZeroVector;

			if (GetIntersectionPathLookPoint(PathLookPoint))
			{
				P_look_center = PathLookPoint;
			}
			else
			{
				P_look_center = P_look_curr;
			}
		}
		else if (!bUsedSpecialLookPoint)
		{
			P_look_center = P_look_curr;
		}
	}

	// Giro por el cruce en curso: el error lateral se mide respecto al recorrido interior. Respecto al carril de salida
	// (proyeccion recortada a su inicio) empujaba al coche en diagonal hacia el, cortando la esquina por el carril
	// contrario de la via a la que giraba.
	if (LaneChangeState != ELaneChangeState::Changing && IsIntersectionTurnActive())
	{
		FVector PathP, PathT;
		if (GetIntersectionPathFrame(PathP, PathT))
		{
			P_center = PathP;
			RightS = FVector::CrossProduct(FVector::UpVector, PathT).GetSafeNormal();
		}
	}

	const FVector UpS = FVector::UpVector;

	const float e_cte = FVector::DotProduct(GetActorLocation() - P_center, RightS);
	LastCrossTrackCm = e_cte;

	FVector Fwd = GetActorForwardVector();
	Fwd = (Fwd - FVector::DotProduct(Fwd, UpS) * UpS).GetSafeNormal();

	FVector ToLook = (P_look_center - GetActorLocation());
	ToLook = (ToLook - FVector::DotProduct(ToLook, UpS) * UpS).GetSafeNormal();

	const float headingErrDeg = FMath::RadiansToDegrees(
		FMath::Atan2(
			FVector::DotProduct(FVector::CrossProduct(Fwd, ToLook), UpS),
			FVector::DotProduct(Fwd, ToLook)));

	// e_cte > 0 = coche a la derecha del centro; en Chaos el volante positivo gira a la derecha,
	// asi que la correccion de Stanley va con signo negativo (hacia el centro).
	const float stanleyRad = -FMath::Atan2(K_CTE * e_cte, FMath::Max(SpeedCmps, EpsV_Cmps));
	const float stanleyDeg = FMath::RadiansToDegrees(stanleyRad);

	const float alpha = FMath::Acos(FMath::Clamp(FVector::DotProduct(Fwd, ToLook), -1.f, 1.f));
	const float alphaSign = (FVector::DotProduct(FVector::CrossProduct(Fwd, ToLook), UpS) >= 0.f) ? 1.f : -1.f;
	const float pureDeg = FMath::RadiansToDegrees(
		FMath::Atan((2.f * WheelbaseCm * FMath::Sin(alphaSign * alpha)) / FMath::Max(50.f, Ld)));

	// Radio de la circunferencia que lleva al punto de mira (pure pursuit): R = Ld / (2 sin a).
	{
		const float SinA = FMath::Abs(FMath::Sin(alpha));
		LastPursuitTurnRadiusCm = SinA > 1e-3f ? FMath::Max(50.f, Ld) / (2.f * SinA) : BIG_NUMBER;
	}

	float cmdDeg = K_Heading * headingErrDeg + stanleyDeg + K_Pure * pureDeg;
	YawDelta = cmdDeg;

	/*if (LaneChangeState == ELaneChangeState::Changing)
	{
		cmdDeg *= 0.88f;
	}*/

	if (LaneChangeState == ELaneChangeState::Changing)
	{
		const bool bForcedMergeChange =
			PreviousSpline &&
			PreviousSpline->bIsForcedMergeLane &&
			PendingTargetLane &&
			PreviousSpline->MergeTargetLane == PendingTargetLane;

		cmdDeg *= bForcedMergeChange ? 1.0f : 0.88f;
	}

	float Steering = FMath::Clamp(cmdDeg / FMath::Max(5.f, MaxSteerDeg), -1.f, 1.f);

	if (SpeedCmps < 200.f && FMath::Abs(e_cte) > 50.f)
	{
		Steering = FMath::Clamp(Steering - FMath::Clamp(0.0010f * e_cte, -0.15f, 0.15f), -1.f, 1.f);
	}

	return Steering;
}

float ATrafficCar::CalculateBrakeInput(const ASplineRoad* SplineRoad, const FVector /*OriginLocation*/)
{
	if (!SplineRoad || !MoveComp) return 0.f;
	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline) return 0.f;

	const float SpeedCmps = FMath::Max(1.f, GetForwardSpeedCmps());
	const float LookTime = 1.5f;
	float LookDistCm = FMath::Clamp(SpeedCmps * LookTime, 300.f, 10000.f);

	const float ds = 200.f;
	const float s = GetCachedDistanceAlongSpline(Spline);
	const float s1 = s + LookDistCm;

	const FVector P0 = Spline->GetLocationAtDistanceAlongSpline(s1 - ds, ESplineCoordinateSpace::World);
	const FVector P1 = Spline->GetLocationAtDistanceAlongSpline(s1, ESplineCoordinateSpace::World);
	const FVector P2 = Spline->GetLocationAtDistanceAlongSpline(s1 + ds, ESplineCoordinateSpace::World);

	const FVector D0 = (P1 - P0).GetSafeNormal();
	const FVector D1 = (P2 - P1).GetSafeNormal();
	const float cosang = FMath::Clamp(FVector::DotProduct(D0, D1), -1.f, 1.f);
	const float deltaRad = FMath::Acos(cosang);
	const float curvature = deltaRad / (2.f * ds);
	const float R = curvature > KINDA_SMALL_NUMBER ? 1.f / curvature : 1e9f;

	const float aLatMax = 400.f;
	const float vTarget = FMath::Sqrt(aLatMax * R);

	float Brake = (SpeedCmps > vTarget) ? FMath::Clamp((SpeedCmps - vTarget) / FMath::Max(100.f, vTarget), 0.f, 1.f) : 0.f;
	const float yawEffect = FMath::GetMappedRangeValueClamped(FVector2D(10.f, 40.f), FVector2D(0.f, 0.3f), FMath::Abs(YawDelta));
	Brake = FMath::Clamp(Brake + yawEffect, 0.f, 1.f);

	if (DebugBrake)
	{
		DrawDebugSphere(GetWorld(), P1, 80.f, 8, FColor::Green, false, 0.f, 0, 1.f);
		DrawDebugDirectionalArrow(GetWorld(), GetActorLocation(), P1, 100.f, FColor::Green, false, 0.f, 0, 1.f);
	}

	if (GetForwardSpeedKmh() <= MinSpeedKmh) return 0.f;
	return Brake;
}

void ATrafficCar::ApplyFeedforwardPedals(float TargetCmps, float CurrentCmps, float DeltaTime)
{
	if (!MoveComp || DeltaTime <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	const float Tau = FMath::Max(0.2f, PedalTrackingTimeSec);
	const float FullThrottle = FMath::Max(50.f, PedalFullThrottleAccelCmps2);
	const float FullBrake = FMath::Max(100.f, PedalFullBrakeDecelCmps2);

	// Si el controlador no actuo el frame anterior (emergencia, parada, otra rama), partir
	// del estado real de los pedales para no dar saltos.
	if (LastPedalCmdFrame + 1 < GFrameCounter)
	{
		LastPedalCmd = MoveComp->GetThrottleInput() - MoveComp->GetBrakeInput();
	}

	// 1) Aceleracion deseada: llegar al objetivo en Tau. Con el IDM a horizonte Tau esto
	//    reproduce su aceleracion (feedforward).
	const float ErrCmps = TargetCmps - CurrentCmps;
	// Fuera de emergencias (que van por el freno TTC / paradas) la deceleracion se limita a
	// la comoda: los topes heuristicos del objetivo dan saltos que no deben ser frenazos.
	const float MaxNormalDecel = FMath::Min(FullBrake, 1.4f * FMath::Max(100.f, IDM_ComfortableDecelCmps2));
	const float MaxNormalAccel = FMath::Min(FullThrottle, FMath::Max(50.f, IDM_MaxAccelCmps2));
	const float DesiredAccel = FMath::Clamp(ErrCmps / Tau, -MaxNormalDecel, MaxNormalAccel);

	// 2) Integral: solo compensa lo que cuesta mantener la velocidad (rozamiento, pendiente,
	//    motor de cada coche). Solo integra cerca del regimen estable: con un objetivo que
	//    cambia a saltos una integral libre se carga y hace oscilar (windup).
	const float Ti = FMath::Max(0.2f, PedalIntegralTimeSec);
	const bool bNearSteady = FMath::Abs(ErrCmps) < KmhToCmps(4.f);
	if (bNearSteady && LastPedalCmd < 0.999f && TargetCmps > KmhToCmps(3.f))
	{
		PedalIntegralCmps2 += (ErrCmps / (Tau * Ti)) * DeltaTime;
	}
	PedalIntegralCmps2 = FMath::Clamp(PedalIntegralCmps2, 0.f, 0.35f * FullThrottle);

	const float CmdAccel = DesiredAccel + PedalIntegralCmps2;

	float Cmd = CmdAccel >= 0.f ? CmdAccel / FullThrottle : CmdAccel / FullBrake;
	Cmd = FMath::Clamp(Cmd, -1.f, 1.f);

	// Zona muerta: deceleraciones suaves se hacen soltando el gas (freno motor), sin freno.
	if (Cmd < 0.f && Cmd > -0.05f)
	{
		Cmd = 0.f;
	}

	// 3) Limite de variacion (jerk). Soltar un pedal es mas rapido que pisarlo.
	float MaxStep;
	if (Cmd > LastPedalCmd)
	{
		MaxStep = (LastPedalCmd < 0.f ? PedalReleaseRatePerSec : PedalThrottleRatePerSec) * DeltaTime;
	}
	else
	{
		MaxStep = (LastPedalCmd > 0.f ? PedalReleaseRatePerSec : PedalBrakeRatePerSec) * DeltaTime;
	}
	// Al cruzar de un pedal a otro, no saltar el cero de golpe.
	float NewCmd = LastPedalCmd + FMath::Clamp(Cmd - LastPedalCmd, -MaxStep, MaxStep);
	if ((LastPedalCmd > 0.f && NewCmd < 0.f) || (LastPedalCmd < 0.f && NewCmd > 0.f))
	{
		NewCmd = 0.f;
	}

	MoveComp->SetThrottleInput(FMath::Max(0.f, NewCmd));
	MoveComp->SetBrakeInput(FMath::Max(0.f, -NewCmd));

	LastPedalCmd = NewCmd;
	LastPedalCmdFrame = GFrameCounter;
}

float ATrafficCar::GetDistanceAlongSplineCm(const USplineComponent* Spline, const FVector& World) const
{
	const float key = Spline->FindInputKeyClosestToWorldLocation(World);
	return Spline->GetDistanceAlongSplineAtSplineInputKey(key);
}

float ATrafficCar::ComputeFollowSpeed_Cmps(const ASplineRoad* SplineRoad, float& SafeSpeed) const
{
	if (!SplineRoad || !MoveComp || !VehicleLeader) return KmhToCmps(SpeedLimitKmh);

	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline) return KmhToCmps(SpeedLimitKmh);

	float gap, dv, v_me, v_ld;
	if (!GetLeaderGapAndDv(Spline, VehicleLeader, gap, dv, v_me, v_ld))
		return KmhToCmps(SpeedLimitKmh);

	const float a = FMath::Max(50.f, MaxAccelCmps2);
	const float b = FMath::Max(50.f, ComfortableDecelCmps2);
	const float T = FMath::Clamp(DesiredHeadwaySec, 0.6f, 3.0f);
	const float s0 = MinGapCm;

	const float s_star = s0 + v_me * T + (dv > 0.f ? (v_me * dv) / FMath::Max(1.f, 2.f * FMath::Sqrt(a * b)) : 0.f);
	const float free_cmps = KmhToCmps(FMath::Min(SpeedLimitKmh, SafeSpeed));
	const float v_ld_cmps = FMath::Max(KmhToCmps(LeaderSpeedFloorKmh), v_ld);

	float target_cmps;
	if (gap <= s_star)
	{
		const float factor = FMath::Clamp(gap / FMath::Max(1.f, s_star), 0.f, 1.f);
		target_cmps = FMath::Min(v_ld_cmps, v_me);
		target_cmps = FMath::Lerp(0.f, target_cmps, factor);
	}
	else
	{
		const float relax = FMath::Clamp((gap - s_star) / FMath::Max(1.f, s_star), 0.f, 0.5f);
		target_cmps = FMath::Lerp(v_me, free_cmps, relax);
	}
	return FMath::Clamp(target_cmps, 0.f, free_cmps);
}

float ATrafficCar::ComputeEndOfLaneSpeed_Cmps(const ASplineRoad* SplineRoad) const
{
	if (!SplineRoad || !MoveComp)
	{
		return KmhToCmps(MaxSpeedKmh);
	}

	float EffectiveSpeedLimitKmh = SpeedLimitKmh;
	if (SplineRoad && SplineRoad->Spline && SplineRoad->bOverrideSpeedLimit)
	{
		const float MyS =
			GetCachedDistanceAlongSpline(SplineRoad->Spline);

		EffectiveSpeedLimitKmh =
			SplineRoad->GetSpeedLimitAtDistance(MyS);
	}

	// Con el mismo factor del conductor que la velocidad libre: sin el, este termino dejaba a todos en el limite exacto
	// aunque el conductor tienda a ir algo por encima.
	const float FreeSpeedCmps =
		KmhToCmps(FMath::Min(MaxSpeedKmh, EffectiveSpeedLimitKmh * GetDriverSpeedVsLimit()));

	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline)
	{
		return FreeSpeedCmps;
	}

	const float s_me = GetCachedDistanceAlongSpline(Spline);
	const float length = Spline->GetSplineLength();
	const float dist_to_end = FMath::Max(0.f, length - s_me);

	const bool bForcedMergeLane =
		SplineRoad &&
		SplineRoad->bIsForcedMergeLane &&
		SplineRoad->MergeTargetLane != nullptr;

	if (bForcedMergeLane)
	{
		// Ya metiendose en el carril de al lado: no frena en medio de la maniobra.
		if (LaneChangeState == ELaneChangeState::Changing)
		{
			return FreeSpeedCmps;
		}
		// Ceda el paso: con hueco no hace falta parar.
		if (SplineRoad == SplineActor && IsYieldMergeLane())
		{
			const float ToStop = FMath::Max(0.f, YieldMergeStopS - s_me);
			if (ToStop < 2500.f && IsYieldMergeClear())
			{
				return FMath::Min(FreeSpeedCmps, FMath::Sqrt(FMath::Square(KmhToCmps(22.f)) + 2.f * 250.f * ToStop));
			}
			return FMath::Min(FreeSpeedCmps, FMath::Sqrt(2.f * 300.f * FMath::Max(0.f, ToStop - MergeEndStopMarginCm)));
		}
		// Sin hueco todavia: frenar a tiempo para quedarse esperando al final del carril. Antes solo frenaba en los
		// ultimos 3,5 m: los coches del Eje70D_M5 llegaban a 45-60 km/h, se pasaban y quedaban cruzados en la autovia.
		return FMath::Min(FreeSpeedCmps,
			FMath::Sqrt(2.f * MergeEndDecelCmps2 * FMath::Max(0.f, dist_to_end - MergeEndStopMarginCm)));
	}

	if (SplineRoad->bOpenEnd && !HasUsableNextRoad())
	{
		return FreeSpeedCmps;
	}

	if (HasUsableNextRoad())
	{
		// Lo siguiente es una incorporacion corta: llegar a ella pudiendo parar en su final (en 24 m no se frena desde 70 km/h
		// y se salian de la carretera).
		const ASplineRoad* Nx = SplineRoad->NextRoads.Num() == 1 ? SplineRoad->NextRoads[0] : nullptr;
		if (Nx && Nx->bIsForcedMergeLane && Nx->MergeTargetLane && Nx->Spline)
		{
			return FMath::Min(FreeSpeedCmps, FMath::Sqrt(2.f * MergeEndDecelCmps2
				* FMath::Max(0.f, dist_to_end + Nx->Spline->GetSplineLength() - MergeEndStopMarginCm)));
		}
		return FreeSpeedCmps;
	}

	if (dist_to_end > StopMarginCm)
	{
		return FreeSpeedCmps;
	}

	const float b = FMath::Max(50.f, ComfortableDecelCmps2);
	const float v_allow_cmps = FMath::Sqrt(2.f * b * FMath::Max(0.f, dist_to_end));

	return FMath::Min(v_allow_cmps, FreeSpeedCmps);
}

float ATrafficCar::GetVehicleSpeed_Cmps(const ATrafficCar* Car) const
{
	if (!Car || !Car->MoveComp) return 0.f;
	return FMath::Max(0.f, Car->GetForwardSpeedCmps());
}

bool ATrafficCar::IsLeaderUsable(const USplineComponent* Spline, const ATrafficCar* Leader, float& OutGapCm) const
{
	OutGapCm = 0.f;
	if (!Spline || !Leader || !SplineActor || !SplineActor->VehicleList) return false;

	const float length = Spline->GetSplineLength();

	const float myCenterS = GetCachedDistanceAlongSpline(Spline);
	const float myFrontS = myCenterS + VehicleLengthCm * 0.5f;

	float leaderRearS = 0.f;
	float leaderFrontS = 0.f;

	if (!SplineActor->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(Leader), leaderRearS, leaderFrontS))
	{
		return false;
	}

	/*float gap = leaderRearS - myFrontS;
	if (gap < 0.f)
	{
		gap += length;
	}

	OutGapCm = FMath::Max(0.f, gap);
	return (OutGapCm > 0.f && OutGapCm <= MaxFollowSightCm);*/

	float gap = leaderRearS - myFrontS;

	const bool bLoop = SplineActor && SplineActor->VehicleList && SplineActor->VehicleList->bLoopLane;

	if (gap < 0.f)
	{
		// Solape: el lider esta pegado o encima (curvatura del carril, empujones, proyeccion de S). Antes se
		// trataba como "sin lider" (o, en un carril en bucle, como un lider a una vuelta entera) y el coche
		// aceleraba a fondo contra el de delante: coches montandose unos encima de otros en la glorieta.
		// Solo es la vuelta del bucle si el "solape" es mayor que la suma de las dos longitudes.
		// Ademas tiene que estar fisicamente delante y cerca: al cruzar un cruce, varios coches ya estan
		// asignados al carril de salida con S recortada a ~0 aunque sigan en la caja, y no deben frenarse entre si
		// (de eso se encarga el sensor frontal, que mira posiciones reales).
		const float OverlapLimitCm = VehicleLengthCm + FMath::Max(Leader->VehicleLengthCm, 100.f) + Leader->TrailerRearExtraCm;
		if (gap > -OverlapLimitCm)
		{
			const FVector ToLeader = Leader->GetActorLocation() - GetActorLocation();
			const float Ahead = FVector::DotProduct(ToLeader, GetActorForwardVector());
			const float HalfSum = 0.5f * VehicleLengthCm + Leader->GetRearHalfLengthCm();
			if (Ahead > 0.f && ToLeader.Size2D() < HalfSum + 250.f)
			{
				OutGapCm = FMath::Max(1.f, Ahead - HalfSum);
				return true;
			}
			if (!bLoop)
			{
				return false;
			}
		}

		if (bLoop)
		{
			gap += length;
		}
		else
		{
			return false;
		}
	}

	OutGapCm = FMath::Max(1.f, gap);
	return OutGapCm <= GetFollowSightCm();
}

float ATrafficCar::GetFollowSightCm() const
{
	return FMath::Max(MaxFollowSightCm, FMath::Min(FollowSightMaxCm, FMath::Max(0.f, GetForwardSpeedCmps()) * FollowSightSec));
}

bool ATrafficCar::GetLeaderGapAndDv(const USplineComponent* Spline, const ATrafficCar* Leader, float& OutGapCm, float& OutDvCmps, float& OutVmeCmps, float& OutVleadCmps) const
{
	OutGapCm = OutDvCmps = OutVmeCmps = OutVleadCmps = 0.f;
	if (!IsLeaderUsable(Spline, Leader, OutGapCm)) return false;

	OutVmeCmps = GetVehicleSpeed_Cmps(this);
	OutVleadCmps = GetVehicleSpeed_Cmps(Leader);
	OutDvCmps = OutVmeCmps - OutVleadCmps;
	return true;
}

void ATrafficCar::GatherVehicleData(EUpdateMode Mode)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, GatherVehicleData);
	if (!bPoolActive)
	{
		return;
	}

	if (!SplineActor || !SplineActor->VehicleList)
	{
		return;
	}

	USplineComponent* Spline = SplineActor->FindComponentByClass<USplineComponent>();
	if (!Spline || !MoveComp)
	{
		return;
	}

	const float DistanceAlongSpline =
		GetCachedDistanceAlongSpline(Spline);

	const float SpeedMs = GetForwardSpeedMs();
	const float HalfLength = VehicleLengthCm * 0.5f;

	if (Mode == EUpdateMode::Register)
	{
		SplineActor->VehicleList->RegisterVehicle(this, DistanceAlongSpline, SpeedMs, HalfLength, TrailerRearExtraCm);
		bRegisteredInVehicleList = true;
	}

	if (Mode == EUpdateMode::Update)
	{
		if (bRegisteredInVehicleList)
		{
			SplineActor->VehicleList->UpdateVehicleData(this, DistanceAlongSpline, SpeedMs, HalfLength, TrailerRearExtraCm);
		}
	}
}

float ATrafficCar::GetUrbanAdjustedTimeHeadwaySec(float LaneLimitKmh) const
{
	const float UrbanT = FMath::Min(IDM_RoadTimeHeadwaySec > 0.f ? IDM_RoadTimeHeadwaySec : IDM_DesiredTimeHeadwaySec, IDM_UrbanTimeHeadwaySec);
	const float Alpha = FMath::GetMappedRangeValueClamped(
		FVector2D(IDM_UrbanSpeedLimitKmh, IDM_UrbanSpeedLimitKmh + 30.f), FVector2D(0.f, 1.f), LaneLimitKmh);
	const float RoadT = IDM_RoadTimeHeadwaySec > 0.f ? IDM_RoadTimeHeadwaySec : IDM_DesiredTimeHeadwaySec;
	return FMath::Lerp(UrbanT, RoadT, Alpha);
}

float ATrafficCar::ComputeIDMTargetSpeed_Cmps(const ASplineRoad* SplineRoad, float SafeSpeedCmps, float DeltaTime) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ComputeIDMTargetSpeed_Cmps);
	if (!SplineRoad || !MoveComp)
	{
		return KmhToCmps(SpeedLimitKmh);
	}

	USplineComponent* Spline = SplineRoad->FindComponentByClass<USplineComponent>();
	if (!Spline)
	{
		return KmhToCmps(SpeedLimitKmh);
	}

	const float CurrentSpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());
	const float LaneLimitKmh = SplineRoad->bOverrideSpeedLimit ? SplineRoad->LaneSpeedLimitKmh: SpeedLimitKmh;
	const float SafeSpeedKmh = FMath::IsFinite(SafeSpeedCmps) ? CmpsToKmh(SafeSpeedCmps): LaneLimitKmh;
	const float DesiredFreeSpeedCmps =KmhToCmps(FMath::Max(0.f, FMath::Min3(LaneLimitKmh * GetDriverSpeedVsLimit(), MaxSpeedKmh, SafeSpeedKmh)));

	float GapCm = -1.f;
	float ClosingSpeedCmps = 0.f;
	float MySpeedCmps = 0.f;
	float LeaderSpeedCmps = 0.f;

	if (VehicleLeader)
	{
		if (!GetLeaderGapAndDv(
			Spline,
			VehicleLeader,
			GapCm,
			ClosingSpeedCmps,
			MySpeedCmps,
			LeaderSpeedCmps))
		{
			GapCm = -1.f;
			ClosingSpeedCmps = 0.f;
		}
	}

	// Perfil del conductor:
	// - DriverHeadwayFactor > 1.0 = conductor más prudente, deja más distancia.
	// - DriverHeadwayFactor < 1.0 = conductor más agresivo, deja menos distancia.
	const float SafeDriverHeadwayFactor =
		FMath::Clamp(DriverHeadwayFactor, 0.75f, 2.20f);

	const float ProfiledHeadwaySec =
		FMath::Max(
			0.6f,
			GetUrbanAdjustedTimeHeadwaySec(LaneLimitKmh) * SafeDriverHeadwayFactor
		);

	// El hueco de atasco (s0) apenas varia entre conductores (2-3 m); la prudencia va en el tiempo T. Con el factor
	// completo (hasta 2,2) algunos coches no arrancaban hasta tener 6-7 m libres delante.
	// Acotado a 2,5-3,5 m: algunos Blueprint traen 6,5 m (no arrancaban hasta tener 7 m libres y, como el sensor
	// y el frenazo los paran a ~3 m, cada arranque de cola llevaba segundos de retraso).
	const float ProfiledMinGapCm =
		FMath::Clamp(
			IDM_MinGapCm * FMath::Clamp(DriverHeadwayFactor, 0.8f, 1.3f),
			250.f,
			350.f
		);

	float EffectiveHeadwaySec = ProfiledHeadwaySec;
	float EffectiveMinGapCm = ProfiledMinGapCm;
	float EffectiveClosingSpeedCmps = ClosingSpeedCmps;

	const ATrafficCar* LeaderTraffic = Cast<ATrafficCar>(VehicleLeader);

	const bool bLeaderObstacleEnteringThisLane =
		LeaderTraffic &&
		LeaderTraffic->LaneChangeState == ELaneChangeState::Changing &&
		LeaderTraffic->bCurrentLaneChangeByObstacle &&
		LeaderTraffic->PendingTargetLane == SplineRoad;

	if (bLeaderObstacleEnteringThisLane)
	{
		// El coche del carril libre no debe "clavar freno" para dejar pasar.
		// Solo reduce un poco para absorber el merge.
		EffectiveHeadwaySec *= 0.68f;
		EffectiveMinGapCm *= 0.80f;
		EffectiveClosingSpeedCmps *= 0.60f;
	}

	float NewSpeedCmps = ComputeIDMNextSpeedCmps(CurrentSpeedCmps, DesiredFreeSpeedCmps, GapCm, EffectiveClosingSpeedCmps, DeltaTime, EffectiveHeadwaySec, EffectiveMinGapCm, IDM_MaxAccelCmps2, IDM_ComfortableDecelCmps2, IDM_AccelerationExponent);

	// Si el IDM pide acelerar, el objetivo se pone a IDM_AccelHorizonSec vista (v + a*h): el control P convierte
	// esa diferencia en acelerador. A un tick vista la diferencia era ~0 y en la glorieta (margen de 0,5 km/h) el
	// acelerador se quedaba en ~0,05: los coches del anillo no pasaban de ~5 km/h, el anillo se llenaba y se bloqueaba.
	if (!bUseFeedforwardPedalController && NewSpeedCmps > CurrentSpeedCmps && DeltaTime < IDM_AccelHorizonSec)
	{
		NewSpeedCmps = ComputeIDMNextSpeedCmps(CurrentSpeedCmps, DesiredFreeSpeedCmps, GapCm, EffectiveClosingSpeedCmps,
			IDM_AccelHorizonSec, EffectiveHeadwaySec, EffectiveMinGapCm, IDM_MaxAccelCmps2, IDM_ComfortableDecelCmps2,
			IDM_AccelerationExponent);
	}

	// Modelo ACC (Treiber & Kesting): el IDM puro frena de mas ante cortes (un coche que se
	// mete delante con hueco pequeno pero yendo mas rapido). Se mezcla con la aceleracion de
	// la heuristica de aceleracion constante (CAH), que solo es muy negativa si de verdad
	// nos acercamos. El TTC sigue como red de seguridad.
	if (bUseFeedforwardPedalController && GapCm > 0.f && DeltaTime > KINDA_SMALL_NUMBER)
	{
		const float v = FMath::Max(0.f, CurrentSpeedCmps);
		const float vl = FMath::Max(0.f, LeaderSpeedCmps);
		const float s = FMath::Max(1.f, GapCm);
		const float b = FMath::Max(1.f, IDM_ComfortableDecelCmps2);

		const float AccIdm = (NewSpeedCmps - v) / DeltaTime;

		// Aceleracion del lider desconocida -> se asume 0 (no acelera ni frena).
		const float AccCah = (v <= vl) ? 0.f : -FMath::Square(v - vl) / (2.f * s);

		if (AccIdm < AccCah)
		{
			constexpr float CoolnessC = 0.99f;
			const float AccAcc = (1.f - CoolnessC) * AccIdm +
				CoolnessC * (AccCah + b * FMath::Tanh((AccIdm - AccCah) / b));
			NewSpeedCmps = FMath::Max(0.f, v + AccAcc * DeltaTime);
		}
	}

	return FMath::Clamp(NewSpeedCmps, 0.f, DesiredFreeSpeedCmps);
}

float ATrafficCar::ComputeLookTimeFromSpeedKmh(float SpeedKmh, float MinLookTime, float MaxLookTime)
{
	return FMath::GetMappedRangeValueClamped(
		FVector2D(0.f, 120.f),
		FVector2D(MinLookTime, MaxLookTime),
		SpeedKmh
	);
}

float ATrafficCar::ComputeIDMNextSpeedCmps(float CurrentSpeedCmps, float DesiredFreeSpeedCmps, float GapCm, float ClosingSpeedCmps, float DeltaTime, float DesiredTimeHeadwaySec, float MinGapCm, float MaxAccelCmps2, float ComfortableDecelCmps2, float AccelerationExponent)
{
	const float v = FMath::Max(0.f, CurrentSpeedCmps);
	const float v0 = FMath::Max(1.f, DesiredFreeSpeedCmps);

	const float a = FMath::Max(1.f, MaxAccelCmps2);
	const float b = FMath::Max(1.f, ComfortableDecelCmps2);
	const float T = FMath::Max(0.1f, DesiredTimeHeadwaySec);
	const float s0 = FMath::Max(1.f, MinGapCm);
	const float delta = FMath::Max(1.f, AccelerationExponent);

	float accelIdm = 0.f;

	if (!FMath::IsFinite(GapCm) || GapCm <= 0.f)
	{
		const float freeTerm = FMath::Pow(v / v0, delta);
		accelIdm = a * (1.f - freeTerm);
	}
	else
	{
		const float sqrtTerm = 2.f * FMath::Sqrt(a * b);
		const float closingTerm = (ClosingSpeedCmps > 0.f)
			? (v * ClosingSpeedCmps) / FMath::Max(1.f, sqrtTerm)
			: 0.f;

		const float sStar = s0 + v * T + closingTerm;
		const float sEff = FMath::Max(1.f, GapCm);

		const float freeTerm = FMath::Pow(v / v0, delta);
		const float interactionTerm = FMath::Square(sStar / sEff);

		accelIdm = a * (1.f - freeTerm - interactionTerm);
	}

	const float SafeDt = FMath::Max(DeltaTime, 1e-3f);
	return FMath::Max(0.f, v + accelIdm * SafeDt);
}

void ATrafficCar::ApplySpawnSpeedProfile()
{
	MaxSpeedKmh = DefaultMaxSpeedKmh;

	if (bRandomizeMaxSpeedOnBeginPlay)
	{
		const float MinKmh = FMath::Min(RandomMinSpeedKmh, RandomMaxSpeedKmh);
		const float MaxKmh = FMath::Max(RandomMinSpeedKmh, RandomMaxSpeedKmh);
		MaxSpeedKmh = FMath::FRandRange(MinKmh, MaxKmh);
	}

	// MaxSpeedKmh se acaba de reescribir: el factor de velocidad del perfil ya no esta aplicado.
	AppliedDriverSpeedFactor = 1.f;

	ApplyAutoBrakingParams();

	if (bDriverFactorsApplied)
	{
		ApplyDriverFactors();
	}
}

float ATrafficCar::ComputeMaxAchievableDecelCmps2() const
{
	const UChaosWheeledVehicleMovementComponent* WheeledMove =
		Cast<UChaosWheeledVehicleMovementComponent>(MoveComp);

	if (!WheeledMove || WheeledMove->Wheels.Num() == 0 || WheeledMove->Mass <= 0.f)
	{
		return ComfortableDecelCmps2;
	}

	const float GravityCmps2 = 981.f;

	float TotalBrakingForceN = 0.f;
	float FrictionMultiplierSum = 0.f;
	int32 NumWheels = 0;

	for (const UChaosVehicleWheel* Wheel : WheeledMove->Wheels)
	{
		if (Wheel && Wheel->WheelRadius > 0.f)
		{
			TotalBrakingForceN += Wheel->MaxBrakeTorque / (Wheel->WheelRadius * 0.01f);
			FrictionMultiplierSum += Wheel->FrictionForceMultiplier;
			NumWheels++;
		}
	}

	if (NumWheels == 0)
	{
		return ComfortableDecelCmps2;
	}

	// Limitado por par de freno / masa
	const float DecelByTorqueCmps2 = (TotalBrakingForceN / WheeledMove->Mass) * 100.f;

	// Limitado por agarre neumatico-asfalto (independiente de la masa: mu * g)
	const float AvgFrictionMultiplier = FrictionMultiplierSum / NumWheels;
	const float DecelByGripCmps2 = AvgFrictionMultiplier * GravityCmps2;

	return FMath::Max(50.f, FMath::Min(DecelByTorqueCmps2, DecelByGripCmps2));
}

float ATrafficCar::ComputeAutoMinGapCm() const
{
	const float JamGapBaseCm = 250.f;
	const float LengthMarginCm = VehicleLengthCm * 0.3f;

	const float RefSpeedCmps = KmhToCmps(FMath::Max(SpeedLimitKmh, MaxSpeedKmh));
	const float SafeDecel = FMath::Max(50.f, ComfortableDecelCmps2);

	// Distancia de frenado a la velocidad de referencia con la deceleracion 'comoda' del vehiculo
	const float BrakingDistCm = (RefSpeedCmps * RefSpeedCmps) / (2.f * SafeDecel);

	// Solo una fraccion como colchon duro: el resto del margen dinamico lo cubre el IDM (s_star)
	const float SafetyFraction = 0.15f;

	return JamGapBaseCm + LengthMarginCm + BrakingDistCm * SafetyFraction;
}

void ATrafficCar::ApplyAutoBrakingParams()
{
	if (!bAutoDeriveBrakingParams || !MoveComp)
	{
		return;
	}

	const float MaxDecelCmps2 = ComputeMaxAchievableDecelCmps2();
	const float ComfortDecelCmps2 = FMath::Max(50.f, MaxDecelCmps2 * ComfortableDecelFactor);

	ComfortableDecelCmps2 = ComfortDecelCmps2;
	IDM_ComfortableDecelCmps2 = ComfortDecelCmps2;

	// ComputeAutoMinGapCm usa ComfortableDecelCmps2, por eso se recalcula despues de fijarlo arriba
	MinGapCm = ComputeAutoMinGapCm();
	// s0 del IDM = hueco de atasco (~2 m). El margen que depende de la velocidad ya lo da el termino v*T del IDM.
	// Antes salia ~11,7 m (incluia parte de la distancia de frenado a la velocidad maxima): colas tres veces mas
	// largas, coches que no arrancaban hasta tener 11 m libres y glorietas que se bloqueaban con 8 coches.
	IDM_MinGapCm = FMath::Clamp(MinGapCm * 0.6f, 150.f, 250.f);
}

void ATrafficCar::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UTrafficVehicleRegistrySubsystem* Registry = GetRegistry())
	{
		Registry->UnregisterCar(this);
	}

	Super::EndPlay(EndPlayReason);
}

ATrafficCar* ATrafficCar::GetFrontCarOnLaneAtS(const ASplineRoad* Lane, float QueryS) const
{
    if (!Lane || !Lane->VehicleList || !Lane->Spline)
    {
        return nullptr;
    }

    AActor* Pred = nullptr;
    AActor* Succ = nullptr;
    Lane->VehicleList->GetNeighborsByDistance(QueryS, Pred, Succ);
    return Cast<ATrafficCar>(Succ);
}

ATrafficCar* ATrafficCar::ResolveEffectiveLeader() const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ResolveEffectiveLeader);
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	if (ForcedPostTransitionLeader.IsValid() && Now <= ForcedPostTransitionLeaderUntil)
	{
		return ForcedPostTransitionLeader.Get();
	}

	if (!SplineActor || !SplineActor->VehicleList || !SplineActor->Spline)
	{
		return nullptr;
	}

	const float CurrentLaneLen = SplineActor->Spline->GetSplineLength();
	if (CurrentLaneLen <= KINDA_SMALL_NUMBER)
	{
		return nullptr;
	}

	const bool bCurrentLaneLoop =
		SplineActor->VehicleList && SplineActor->VehicleList->bLoopLane;

	auto ClampSOnLane = [](float S, float Len, bool bLoop) -> float
	{
		if (Len <= KINDA_SMALL_NUMBER)
		{
			return 0.f;
		}

		if (bLoop)
		{
			while (S < 0.f)
			{
				S += Len;
			}

			while (S >= Len)
			{
				S -= Len;
			}

			return S;
		}

		return FMath::Clamp(S, 0.f, Len);
	};

	auto ForwardDeltaOnLane = [&](float FromS, float ToS, float Len, bool bLoop) -> float
	{
		const float A = ClampSOnLane(FromS, Len, bLoop);
		const float B = ClampSOnLane(ToS, Len, bLoop);

		float D = B - A;

		if (bLoop)
		{
			if (D < 0.f)
			{
				D += Len;
			}
			return D;
		}

		return D;
	};

	auto ComputeGapToCarOnLane = [&](
		const ASplineRoad* Lane,
		const ATrafficCar* OtherCar,
		float QueryS,
		float& OutGapCm) -> bool
	{
		OutGapCm = BIG_NUMBER;

		if (!Lane || !Lane->Spline || !Lane->VehicleList || !OtherCar || OtherCar == this)
		{
			return false;
		}

		const float LaneLen = Lane->Spline->GetSplineLength();
		if (LaneLen <= KINDA_SMALL_NUMBER)
		{
			return false;
		}

		const bool bLoop = Lane->VehicleList->bLoopLane;

		const float MyFrontS =
			ClampSOnLane(
				QueryS + VehicleLengthCm * 0.5f,
				LaneLen,
				bLoop
			);

		float OtherRearS = 0.f;
		float OtherFrontS = 0.f;

		bool bHaveBounds = false;

		if (OtherCar->SplineActor == Lane)
		{
			bHaveBounds =
				Lane->VehicleList->GetVehicleBounds(
					const_cast<ATrafficCar*>(OtherCar),
					OtherRearS,
					OtherFrontS
				);
		}

		// Fallback importante:
		// si el coche está cambiando de carril, puede que todavía no esté
		// registrado en el VehicleList de este carril, pero físicamente ya lo invade.
		if (!bHaveBounds)
		{

			const float OtherCenterS =
				OtherCar->GetCachedDistanceAlongSpline(Lane->Spline);

			const float OtherHalfLen =
				FMath::Max(150.f, OtherCar->VehicleLengthCm * 0.5f);

			OtherRearS =
				ClampSOnLane(
					OtherCenterS - OtherHalfLen - OtherCar->TrailerRearExtraCm,
					LaneLen,
					bLoop
				);

			OtherFrontS =
				ClampSOnLane(
					OtherCenterS + OtherHalfLen,
					LaneLen,
					bLoop
				);

			bHaveBounds = true;
		}

		if (!bHaveBounds)
		{
			return false;
		}

		float GapCm = ForwardDeltaOnLane(MyFrontS, OtherRearS, LaneLen, bLoop);

		// En carriles no circulares, si el delta sale negativo, el coche no está delante.
		if (!bLoop && GapCm < 0.f)
		{
			return false;
		}

		// Evita coger coches que están prácticamente encima o detrás por error de proyección.
		if (GapCm < 0.f)
		{
			return false;
		}

		OutGapCm = GapCm;
		return OutGapCm <= GetFollowSightCm();
	};

	auto FindChangingCarAffectingLaneAhead = [&](
		const ASplineRoad* Lane,
		float QueryS,
		float& OutBestGapCm) -> ATrafficCar*
	{
		OutBestGapCm = BIG_NUMBER;

		if (!Lane || !Lane->Spline || !Lane->VehicleList || !GetWorld())
		{
			return nullptr;
		}

		ATrafficCar* BestGhostLeader = nullptr;

		const TArray<ATrafficCar*>& AllCars = RegistryLaneActivityCars(this);

		for (AActor* Actor : AllCars)
		{
			ATrafficCar* Other = Cast<ATrafficCar>(Actor);

			if (!Other || Other == this || !Other->bPoolActive)
			{
				continue;
			}

			if (Other->LaneChangeState != ELaneChangeState::Changing)
			{
				continue;
			}

			const bool bEnteringThisLane = Other->PendingTargetLane == Lane && Other->SplineActor != Lane;
			const bool bLeavingThisLane = Other->PreviousSpline == Lane;
			const bool bAlreadyOnThisLane = Other->SplineActor == Lane;
			const bool bAffectsLane = bAlreadyOnThisLane || bEnteringThisLane || bLeavingThisLane;
			const bool bObstacleEnteringThisLane = bEnteringThisLane && Other->bCurrentLaneChangeByObstacle;

			if (!bAffectsLane)
			{
				continue;
			}

			// Si un coche está ENTRANDO en mi carril, no lo trato como líder fantasma
			// desde el primer instante. Si no, todo el carril receptor se frena antes
			// de que el coche haya invadido realmente el carril.
			if (bEnteringThisLane)
			{
				const float OtherAlpha = Other->ComputeLaneChangeBlendAlpha();
				const float RequiredAlpha = bObstacleEnteringThisLane ? FMath::Clamp(ObstacleGhostLeaderActivationAlpha, 0.24f, 0.40f): 0.18f;

				if (OtherAlpha < RequiredAlpha)
				{
					continue;
				}
			}

			float GapCm = BIG_NUMBER;
			if (!ComputeGapToCarOnLane(Lane, Other, QueryS, GapCm))
			{
				continue;
			}

			// Solo nos interesan como líder fantasma si están relativamente cerca.
			// Si están lejísimos, el líder normal ya es suficiente.
			const float GhostLeaderLookAheadCm =
				bObstacleEnteringThisLane
				? FMath::Min(MaxFollowSightCm, 5000.f)
				: FMath::Min(MaxFollowSightCm, 6500.f);

			if (GapCm > GhostLeaderLookAheadCm)
			{
				continue;
			}

			if (GapCm < OutBestGapCm)
			{
				OutBestGapCm = GapCm;
				BestGhostLeader = Other;
			}
		}

		return BestGhostLeader;
	};


	const float MyCurrentS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	ATrafficCar* CurrentLaneLeader =
		Cast<ATrafficCar>(
			SplineActor->VehicleList->GetLeader(
				const_cast<ATrafficCar*>(this)
			)
		);

	float CurrentLaneLeaderGap = BIG_NUMBER;
	if (CurrentLaneLeader)
	{
		float TmpGap = BIG_NUMBER;

		if (IsLeaderUsable(SplineActor->Spline, CurrentLaneLeader, TmpGap))
		{
			CurrentLaneLeaderGap = TmpGap;
		}
	}

	// En el anillo, el coche que va a salir no sigue al que circula mas alla de su salida: se va antes de
	// alcanzarlo (el sensor frontal ya mira la trayectoria por la salida). Sin esto, con el anillo lleno cada coche
	// esperaba al de delante, nadie llegaba a su salida y la glorieta se bloqueaba en circulo.
	if (CurrentLaneLeader && CurrentLaneLeaderGap < BIG_NUMBER && SplineActor->bIsRoundaboutRing)
	{
		float DistToExitCm = 0.f;
		float ExitSOnRing = -1.f;
		if (GetRoundaboutDistanceToDesiredExit(DistToExitCm, ExitSOnRing) &&
			CurrentLaneLeaderGap + VehicleLengthCm * 0.5f > DistToExitCm + 100.f)
		{
			CurrentLaneLeader = nullptr;
			CurrentLaneLeaderGap = BIG_NUMBER;
		}
	}

	// Nuevo: líder fantasma en mi carril actual.
	// Esto detecta coches que están entrando/saliendo de mi carril antes de que el VehicleList
	// los considere oficialmente como líder.
	float GhostCurrentGap = BIG_NUMBER;
	ATrafficCar* GhostCurrentLeader =
		FindChangingCarAffectingLaneAhead(
			SplineActor,
			MyCurrentS,
			GhostCurrentGap
		);

	ATrafficCar* BestLeader = CurrentLaneLeader;
	float BestGap = CurrentLaneLeaderGap;

	if (GhostCurrentLeader && GhostCurrentGap < BestGap)
	{
		BestLeader = GhostCurrentLeader;
		BestGap = GhostCurrentGap;
	}

	// Si yo no estoy cambiando de carril, con el líder actual + líder fantasma basta.
	if (LaneChangeState != ELaneChangeState::Changing || !PendingTargetLane || !PendingTargetLane->Spline)
	{
		return BestLeader;
	}

	const float Alpha = ComputeLaneChangeBlendAlpha();

	// Mientras la maniobra está empezando, todavía pesa más el carril actual.
	// Pero mantenemos el líder fantasma, porque puede haber un coche invadiendo mi trayectoria.
	if (Alpha < 0.15f)
	{
		return BestLeader;
	}


	const float TargetProjectedNowS =
		GetCachedDistanceAlongSpline(PendingTargetLane->Spline);

	float QueryS = TargetProjectedNowS;

	if (Alpha >= 0.65f && PendingTargetS >= 0.f)
	{
		const float PendingLaneLen =
			PendingTargetLane->Spline->GetSplineLength();

		QueryS =
			FMath::Clamp(
				FMath::Max(TargetProjectedNowS, PendingTargetS),
				0.f,
				PendingLaneLen
			);
	}

	ATrafficCar* TargetLaneLeader =
		GetFrontCarOnLaneAtS(PendingTargetLane, QueryS);

	float TargetLaneLeaderGap = BIG_NUMBER;
	if (TargetLaneLeader)
	{
		ComputeGapToCarOnLane(
			PendingTargetLane,
			TargetLaneLeader,
			QueryS,
			TargetLaneLeaderGap
		);
	}

	float GhostTargetGap = BIG_NUMBER;
	ATrafficCar* GhostTargetLeader =
		FindChangingCarAffectingLaneAhead(
			PendingTargetLane,
			QueryS,
			GhostTargetGap
		);

	// Elegimos siempre el líder más restrictivo:
	// el que deja menos hueco útil por delante.
	if (TargetLaneLeader && TargetLaneLeaderGap < BestGap)
	{
		BestLeader = TargetLaneLeader;
		BestGap = TargetLaneLeaderGap;
	}

	if (GhostTargetLeader && GhostTargetGap < BestGap)
	{
		BestLeader = GhostTargetLeader;
		BestGap = GhostTargetGap;
	}

	return BestLeader;
}

float ATrafficCar::GetCurrentLaneSpeedLimitKmh() const
{
    if (!SplineActor || !SplineActor->Spline)
    {
        return SpeedLimitKmh;
    }

    if (!SplineActor->bOverrideSpeedLimit)
    {
        return SpeedLimitKmh;
    }

    const float MyS =
        GetCachedDistanceAlongSpline(SplineActor->Spline);

    return SplineActor->GetSpeedLimitAtDistance(MyS);
}

float ATrafficCar::GetPreviewedLaneSpeedLimitKmh() const
{
	if (!SplineActor || !SplineActor->Spline || !MoveComp)
	{
		return SpeedLimitKmh;
	}

	const float CurrentLimitKmh = GetCurrentLaneSpeedLimitKmh();

	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);

	const float CurrentSpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());

	const float LookAheadCm = FMath::Clamp(
		CurrentSpeedCmps * SpeedLimitPreviewTimeSec,
		SpeedLimitPreviewMinCm,
		SpeedLimitPreviewMaxCm
	);

	float DistanceToChangeCm = BIG_NUMBER;
	float UpcomingLimitKmh = CurrentLimitKmh;

	const bool bHasLowerLimitAhead =
		SplineActor->GetUpcomingLowerSpeedLimit(
			MyS,
			LookAheadCm,
			DistanceToChangeCm,
			UpcomingLimitKmh
		);

	if (!bHasLowerLimitAhead)
	{
		return CurrentLimitKmh;
	}

	const float TargetCmps = KmhToCmps(UpcomingLimitKmh);

	const float Decel = FMath::Max(
		50.f,
		SpeedLimitPreviewDecelCmps2
	);

	const float AllowedSpeedCmps = FMath::Sqrt(
		FMath::Max(
			0.f,
			TargetCmps * TargetCmps + 2.f * Decel * DistanceToChangeCm
		)
	);

	const float AllowedSpeedKmh = CmpsToKmh(AllowedSpeedCmps);

	return FMath::Min(CurrentLimitKmh, AllowedSpeedKmh);
}

void ATrafficCar::ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile Profile)
{
	const FTrafficVehicleSpeedProfile* SelectedProfile = nullptr;

	switch (Profile)
	{
	case ETrafficRoadSpeedProfile::City:
		SelectedProfile = &CitySpeedProfile;
		break;

	case ETrafficRoadSpeedProfile::Road:
		SelectedProfile = &RoadSpeedProfile;
		break;

	case ETrafficRoadSpeedProfile::Highway:
		SelectedProfile = &HighwaySpeedProfile;
		break;

	default:
		SelectedProfile = &CitySpeedProfile;
		break;
	}

	DefaultMaxSpeedKmh = SelectedProfile->DefaultMaxSpeedKmh;
	MaxSpeedKmh = SelectedProfile->MaxSpeedKmh;
	MinSpeedKmh = SelectedProfile->MinSpeedKmh;
	SpeedLimitKmh = SelectedProfile->SpeedLimitKmh;
	RandomMinSpeedKmh = SelectedProfile->RandomMinSpeedKmh;
	RandomMaxSpeedKmh = SelectedProfile->RandomMaxSpeedKmh;
	AppliedDriverSpeedFactor = 1.f;

	// Si el vehiculo deriva sus parametros de frenada de la fisica real, hay que
	// recalcularlos aqui tambien: este perfil puede aplicarse directamente sobre
	// coches ya activos (fuera del ciclo BeginPlay/ApplySpawnSpeedProfile), y
	// ComputeAutoMinGapCm depende de SpeedLimitKmh/MaxSpeedKmh, que acabamos de cambiar.
	ApplyAutoBrakingParams();

	// Reaplicar el perfil de conductor (velocidad y frenada acaban de reescribirse).
	if (bDriverFactorsApplied)
	{
		ApplyDriverFactors();
	}
}
