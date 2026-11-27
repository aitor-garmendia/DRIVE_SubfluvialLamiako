// ATrafficCar -- Obstaculos, cierres de carril y colas tras obstaculo.
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "ProfilingDebugging/CsvProfiler.h"
CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);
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

bool ATrafficCar::FindObstacleAhead(float& OutDistanceCm, float& OutStopDistanceCm) const
{
	OutDistanceCm = BIG_NUMBER;
	OutStopDistanceCm = BIG_NUMBER;

	if (!bReactToRoadObstacles || !SplineActor || !SplineActor->Spline || !GetWorld())
	{
		return false;
	}

	UGameInstance* GI = GetWorld()->GetGameInstance();
	if (!GI)
	{
		return false;
	}

	URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>();
	if (!Net)
	{
		return false;
	}

	const float MyS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	FTrafficLaneObstacle Obstacle;
	float DistanceCm = BIG_NUMBER;

	const float SpeedCmps = MoveComp ? FMath::Max(0.f, GetForwardSpeedCmps()): 0.f;
	const float DynamicObstacleLookAheadCm = FMath::Max(ObstacleLookAheadCm, SpeedCmps * 3.0f + VehicleLengthCm * 2.0f);
	const bool bFound = Net->GetNearestObstacleAhead(SplineActor, MyS, DynamicObstacleLookAheadCm, Obstacle, DistanceCm);

	if (!bFound)
	{
		return false;
	}

	OutDistanceCm = DistanceCm;
	OutStopDistanceCm = FMath::Max(
		0.f,
		DistanceCm - Obstacle.StopBeforeObstacleCm
	);

	return true;
}

bool ATrafficCar::TryGetQueuedObstacleFromLeader(
	float& OutDistanceCm,
	float& OutStopDistanceCm
) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, TryGetQueuedObstacleFromLeader);
	OutDistanceCm = BIG_NUMBER;
	OutStopDistanceCm = BIG_NUMBER;

	if (!SplineActor || !SplineActor->Spline || !VehicleLeader)
	{
		return false;
	}

	const ATrafficCar* LeaderCar = Cast<ATrafficCar>(VehicleLeader);
	if (!LeaderCar || !LeaderCar->IsPoolActive())
	{
		return false;
	}

	if (LeaderCar->SplineActor != SplineActor)
	{
		return false;
	}

	if (!LeaderCar->bHasObstacleAhead &&
		!LeaderCar->bMandatoryObstacleAvoidance)
	{
		return false;
	}

	if (LeaderCar->DistanceToObstacleCm >= BIG_NUMBER * 0.5f ||
		LeaderCar->DistanceToObstacleStopCm >= BIG_NUMBER * 0.5f)
	{
		return false;
	}

	float GapCm = BIG_NUMBER;
	float DvCmps = 0.f;
	float VMeCmps = 0.f;
	float VLeadCmps = 0.f;

	const bool bHasGap =
		GetLeaderGapAndDv(
			SplineActor->Spline,
			LeaderCar,
			GapCm,
			DvCmps,
			VMeCmps,
			VLeadCmps
		);

	if (!bHasGap)
	{
		return false;
	}

	const float MaxPropagationGapCm =
		FMath::Max(
			ObstacleQueueMaxLookBehindCm,
			VehicleLengthCm * 4.0f
		);

	if (GapCm > MaxPropagationGapCm)
	{
		return false;
	}

	const bool bLeaderLooksQueued =
		LeaderCar->GetForwardSpeedKmh() < 6.0f ||
		LeaderCar->LaneChangeState == ELaneChangeState::Changing ||
		LeaderCar->bMandatoryObstacleAvoidance;

	if (!bLeaderLooksQueued)
	{
		return false;
	}

	OutDistanceCm =
		GapCm + FMath::Max(0.f, LeaderCar->DistanceToObstacleCm);

	OutStopDistanceCm =
		GapCm + FMath::Max(0.f, LeaderCar->DistanceToObstacleStopCm);

	return true;
}

float ATrafficCar::ComputeObstacleTargetSpeed_Cmps() const
{
	float DistCm = BIG_NUMBER;
	float StopDistCm = BIG_NUMBER;

	if (!FindObstacleAhead(DistCm, StopDistCm))
	{
		return BIG_NUMBER;
	}

	const float RemainingToStopCm = FMath::Max(0.f, StopDistCm);

	const float HardStopCm =
		FMath::Max(120.f, ObstacleHardBrakeDistanceCm);

	const float CreepCmps =
		KmhToCmps(ObstacleCreepSpeedKmh);

	// Frenada cómoda/progresiva.
	// Cuanto menor sea este valor, antes empieza a frenar.
	const float Decel =
		FMath::Max(120.f, ComfortableDecelCmps2 * 0.55f);

	// Zona desde la que empezamos a preparar la frenada.
	// Para coches rápidos conviene que sea muy amplia.
	const float EarlyBrakeZoneCm =
		FMath::Max(
			ObstacleAvoidanceStartCm,
			FMath::Max(9000.f, VehicleLengthCm * 8.0f)
		);

	// Si aún está lejísimos, no limitar.
	if (DistCm > EarlyBrakeZoneCm)
	{
		return BIG_NUMBER;
	}

	// Si ya está en la zona final, casi parado.
	if (RemainingToStopCm <= HardStopCm)
	{
		return KmhToCmps(1.0f);
	}

	const float SafetyBufferCm = FMath::Max(350.f, VehicleLengthCm * 0.8f);

	const float EffectiveRemainingCm =
		FMath::Max(0.f, RemainingToStopCm - SafetyBufferCm);

	const float AllowedSpeedCmps =
		FMath::Sqrt(2.f * Decel * EffectiveRemainingCm);

	const float MaxAllowedCmps =
		KmhToCmps(SpeedLimitKmh);

	// Zona final de aproximación lenta.
	const float SlowApproachZoneCm =
		FMath::Max(1800.f, VehicleLengthCm * 3.0f);

	if (RemainingToStopCm <= SlowApproachZoneCm)
	{
		const float Alpha = FMath::Clamp(
			(RemainingToStopCm - HardStopCm) /
			FMath::Max(1.f, SlowApproachZoneCm - HardStopCm),
			0.f,
			1.f
		);

		const float CrawlCmps =
			FMath::Lerp(KmhToCmps(1.5f), CreepCmps, Alpha);

		return FMath::Clamp(
			FMath::Min(AllowedSpeedCmps, CrawlCmps),
			0.f,
			CreepCmps
		);
	}

	// Parte principal: velocidad permitida por distancia de frenado.
	return FMath::Clamp(
		AllowedSpeedCmps,
		CreepCmps,
		MaxAllowedCmps
	);
}

bool ATrafficCar::IsObstacleAvoidanceAllowed() const
{
    if (!bReactToRoadObstacles)
    {
        return false;
    }

    if (!bEnableLaneChange)
    {
        return false;
    }

    if (!MoveComp || !SplineActor || !SplineActor->Spline)
    {
        return false;
    }

    if (LaneChangeState != ELaneChangeState::None)
    {
        return false;
    }

    if (IsInIntersectionProtectionZone())
    {
        return false;
    }

    if (SplineActor->bIsRoundaboutApproach ||
        SplineActor->bIsRoundaboutRing ||
        SplineActor->bIsRoundaboutExit)
    {
        return false;
    }

    if (SplineActor->bIsIntersectionApproach ||
        SplineActor->bIsIntersectionExit)
    {
        return false;
    }

    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

    const float EffectiveCooldown =
        bMandatoryObstacleAvoidance
        ? FMath::Min(ObstacleRetryIntervalSec, 0.10f)
        : FMath::Min(LaneChangeCooldownSec, 0.25f);

    if ((Now - LastLaneChangeWorldTime) < EffectiveCooldown)
    {
        return false;
    }

    return true;
}

bool ATrafficCar::TryEvaluateObstacleInsertionAtS(
	ASplineRoad* CandidateLane,
	float CandidateS,
	float StuckAlpha,
	float& OutAdjustedTargetS)
{
	OutAdjustedTargetS = -1.f;

	if (!CandidateLane || !CandidateLane->Spline || !CandidateLane->VehicleList)
	{
		return false;
	}

	if (!MoveComp)
	{
		return false;
	}

	const float CandidateLaneLength =
		CandidateLane->Spline->GetSplineLength();

	if (CandidateLaneLength <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	CandidateS = FMath::Clamp(
		CandidateS,
		0.f,
		CandidateLaneLength
	);

	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;

	CandidateLane->VehicleList->GetNeighborsByDistance(
		CandidateS,
		BackA,
		FrontA
	);

	ATrafficCar* BackCar = Cast<ATrafficCar>(BackA);
	ATrafficCar* FrontCar = Cast<ATrafficCar>(FrontA);

	const float MyHalf = VehicleLengthCm * 0.5f;

	float SlotFrontRearS = BIG_NUMBER;
	float SlotFrontFrontS = BIG_NUMBER;
	float SlotBackRearS = -BIG_NUMBER;
	float SlotBackFrontS = -BIG_NUMBER;

	const bool bHaveFrontBounds =
		FrontCar &&
		FrontCar->IsPoolActive() &&
		CandidateLane->VehicleList->GetVehicleBounds(
			FrontCar,
			SlotFrontRearS,
			SlotFrontFrontS
		);

	const bool bHaveBackBounds =
		BackCar &&
		BackCar->IsPoolActive() &&
		CandidateLane->VehicleList->GetVehicleBounds(
			BackCar,
			SlotBackRearS,
			SlotBackFrontS
		);

	const float MySpeedCmps =
		FMath::Max(0.f, GetForwardSpeedCmps());

	float RequiredFrontGap =
		FMath::Lerp(
			FMath::Max(1650.f, VehicleLengthCm * 3.00f),
			FMath::Max(1250.f, VehicleLengthCm * 2.35f),
			StuckAlpha
		);

	float RequiredBackGap =
		FMath::Lerp(
			FMath::Max(1900.f, VehicleLengthCm * 3.50f),
			FMath::Max(1350.f, VehicleLengthCm * 2.70f),
			StuckAlpha
		);

	const float RelativeSpeedRelax =
		FMath::Lerp(1.0f, 0.65f, StuckAlpha);

	if (BackCar && BackCar->MoveComp)
	{
		const float BackSpeedCmps =
			FMath::Max(0.f, BackCar->GetForwardSpeedCmps());

		const float ClosingBackCmps =
			FMath::Max(0.f, BackSpeedCmps - MySpeedCmps);

		RequiredBackGap += ClosingBackCmps * 1.15f * RelativeSpeedRelax;
	}

	if (FrontCar && FrontCar->MoveComp)
	{
		const float FrontSpeedCmps =
			FMath::Max(0.f, FrontCar->GetForwardSpeedCmps());

		const float ClosingFrontCmps =
			FMath::Max(0.f, MySpeedCmps - FrontSpeedCmps);

		RequiredFrontGap += ClosingFrontCmps * 0.95f * RelativeSpeedRelax;
	}

	float AdjustedTargetS = CandidateS;

	if (bHaveFrontBounds && bHaveBackBounds)
	{
		const float SlotStartS =
			SlotBackFrontS + RequiredBackGap + MyHalf;

		const float SlotEndS =
			SlotFrontRearS - RequiredFrontGap - MyHalf;

		if (SlotEndS < SlotStartS)
		{
			return false;
		}

		AdjustedTargetS = FMath::Clamp(
			CandidateS,
			SlotStartS,
			SlotEndS
		);
	}
	else if (bHaveFrontBounds)
	{
		AdjustedTargetS =
			SlotFrontRearS -
			RequiredFrontGap -
			MyHalf;

		// No queremos que el coche tenga que irse muy hacia atrás para meterse.
		const float CandidateCurrentS =
			GetCachedDistanceAlongSpline(CandidateLane->Spline);

		if (AdjustedTargetS < CandidateCurrentS - 200.f)
		{
			return false;
		}
	}
	else if (bHaveBackBounds)
	{
		AdjustedTargetS =
			SlotBackFrontS +
			RequiredBackGap +
			MyHalf;
	}

	AdjustedTargetS = FMath::Clamp(
		AdjustedTargetS,
		0.f,
		CandidateLaneLength
	);

	const float MyRearTargetS = AdjustedTargetS - MyHalf;
	const float MyFrontTargetS = AdjustedTargetS + MyHalf;

	if (FrontCar && FrontCar->IsPoolActive())
	{
		float FrontRearS = 0.f;
		float FrontFrontS = 0.f;

		if (CandidateLane->VehicleList->GetVehicleBounds(
			FrontCar,
			FrontRearS,
			FrontFrontS))
		{
			const float GapFront =
				FrontRearS - MyFrontTargetS;

			const float FrontGapToleranceCm = 10.f;

			if (GapFront + FrontGapToleranceCm < RequiredFrontGap)
			{
				return false;
			}
		}
	}

	if (BackCar && BackCar->IsPoolActive())
	{
		float BackRearS = 0.f;
		float BackFrontS = 0.f;

		if (CandidateLane->VehicleList->GetVehicleBounds(
			BackCar,
			BackRearS,
			BackFrontS))
		{
			const float GapBack =
				MyRearTargetS - BackFrontS;

			if (GapBack < RequiredBackGap)
			{
				return false;
			}
		}
	}

	const float OccupancyWindow =
		FMath::Lerp(
			FMath::Max(1100.f, VehicleLengthCm * 2.20f),
			FMath::Max(800.f, VehicleLengthCm * 1.65f),
			StuckAlpha
		);

	if (IsTargetLaneSegmentOccupied(
		CandidateLane,
		AdjustedTargetS,
		OccupancyWindow))
	{
		return false;
	}

	const float RemainingOnCandidate =
		CandidateLaneLength - AdjustedTargetS;

	const float MinRemainingOnCandidate =
		FMath::Lerp(
			FMath::Max(900.f, VehicleLengthCm * 1.8f),
			FMath::Max(300.f, VehicleLengthCm * 0.70f),
			StuckAlpha
		);

	if (RemainingOnCandidate < MinRemainingOnCandidate)
	{
		return false;
	}

	OutAdjustedTargetS = AdjustedTargetS;
	return true;
}

float ATrafficCar::GetMaxObstacleInsertionAheadCm(float InDistanceToObstacleCm) const
{
	if (InDistanceToObstacleCm >= 6000.f)
	{
		return FMath::Clamp(InDistanceToObstacleCm * 0.90f, 4000.f, 6200.f);
	}

	if (InDistanceToObstacleCm >= 3000.f)
	{
		return FMath::Clamp(InDistanceToObstacleCm * 0.92f, 3000.f, 5200.f);
	}

	if (InDistanceToObstacleCm >= 1600.f)
	{
		return FMath::Clamp(InDistanceToObstacleCm * 0.90f, 1800.f, 3800.f);
	}

	if (InDistanceToObstacleCm >= 900.f)
	{
		return FMath::Clamp(InDistanceToObstacleCm * 1.00f, 1700.f, 2500.f);
	}

	return FMath::Clamp(InDistanceToObstacleCm * 1.00f, 1200.f, 1800.f);
}

bool ATrafficCar::TryObstacleLaneCandidate(ASplineRoad* CandidateLane, float InDistanceToObstacleCm, float& OutTargetS)
{
	OutTargetS = -1.f;

	if (!CandidateLane || !CandidateLane->Spline || !CandidateLane->VehicleList)
	{
		return false;
	}

	if (!SplineActor || !SplineActor->Spline)
	{
		return false;
	}

	if (!IsLaneChangeCandidateAllowed(CandidateLane))
	{
		return false;
	}

	const float CandidateCurrentS =
		GetCachedDistanceAlongSpline(CandidateLane->Spline);

	// No cambiar a un carril que ya está cerrado justo donde voy a entrar.
	if (!CandidateLane->IsLaneOpenAtDistance(CandidateCurrentS))
	{
		return false;
	}

	// No cambiar a un carril que se va a cerrar demasiado pronto.
	float CandidateClosureDistCm = BIG_NUMBER;
	float CandidateClosureS = -1.f;

	if (CandidateLane->GetNearestClosureAhead(CandidateCurrentS, ObstacleAvoidanceStartCm, CandidateClosureDistCm, CandidateClosureS))
	{
		const float MinDistanceToTargetClosureCm = FMath::Max(2500.f, VehicleLengthCm * 5.0f);

		if (CandidateClosureDistCm < MinDistanceToTargetClosureCm)
		{
			return false;
		}
	}

	float CandidateObstacleDist = BIG_NUMBER;
	float CandidateStopDist = BIG_NUMBER;

	// No cambiar a otro carril que también tiene obstáculo físico.
	if (FindObstacleAheadOnLane(CandidateLane, CandidateCurrentS, ObstacleAvoidanceStartCm, CandidateObstacleDist, CandidateStopDist))
	{
		return false;
	}

	const float CandidateLaneLength = CandidateLane->Spline->GetSplineLength();
	if (CandidateLaneLength <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	const float WaitTime =
		ObstacleAvoidanceFirstSeenTime > -BIG_NUMBER * 0.5f
		? Now - ObstacleAvoidanceFirstSeenTime
		: 0.f;

	const float RawStuckAlpha =
		FMath::Clamp(
			(WaitTime - FMath::Max(0.2f, ObstacleQueueBypassAfterSec)) /
			FMath::Max(0.75f, ObstacleMaxQueueBypassWaitSec),
			0.f,
			1.f
		);

	const bool bStoppedObstacleQueue = GetForwardSpeedKmh() < 3.0f && InDistanceToObstacleCm <= ObstacleMandatoryAvoidanceDistanceCm;
	float SafetyStuckAlpha = FMath::Min(RawStuckAlpha, 0.30f);

	if (bStoppedObstacleQueue && WaitTime >= 0.15f)
	{
		SafetyStuckAlpha =
			FMath::Clamp(
				FMath::Max(RawStuckAlpha, 0.50f),
				0.f,
				0.70f
			);
	}

	const float FarOffsetCm = FMath::Clamp(GetForwardSpeedKmh() * 16.f, 300.f, 750.f);
	const float NearOffsetCm = FMath::Clamp(GetForwardSpeedKmh() * 7.f, 150.f, 360.f);

	const float UrgencyAlpha = 1.f - FMath::Clamp(InDistanceToObstacleCm / FMath::Max(1.f, ObstacleMandatoryAvoidanceDistanceCm), 0.f, 1.f);
	const float NormalInsertOffsetCm = FMath::Lerp(FarOffsetCm, NearOffsetCm, UrgencyAlpha);
	const float DeadlockOffsetCm = FMath::Clamp(GetForwardSpeedKmh() * 5.f, 120.f, 280.f);
	const float InsertOffsetCm = FMath::Lerp(NormalInsertOffsetCm, DeadlockOffsetCm, SafetyStuckAlpha);
	const float BaseTargetS = FMath::Clamp(CandidateCurrentS + InsertOffsetCm, 0.f, CandidateLaneLength);

	TArray<float> CandidateTargets;
	CandidateTargets.Add(BaseTargetS);

	const float ForwardSearchCm =
		bStoppedObstacleQueue
		? FMath::Lerp(2800.f, 5200.f, SafetyStuckAlpha)
		: FMath::Lerp(1800.f, 3200.f, SafetyStuckAlpha);

	const float BackwardSearchCm =
		bStoppedObstacleQueue
		? FMath::Lerp(700.f, 1400.f, SafetyStuckAlpha)
		: FMath::Lerp(400.f, 800.f, SafetyStuckAlpha);

	const float StepCm =
		bStoppedObstacleQueue
		? 350.f
		: 500.f;

	for (float Offset = StepCm; Offset <= ForwardSearchCm; Offset += StepCm)
	{
		CandidateTargets.Add(
			FMath::Clamp(
				BaseTargetS + Offset,
				0.f,
				CandidateLaneLength
			)
		);
	}

	for (float Offset = StepCm; Offset <= BackwardSearchCm; Offset += StepCm)
	{
		CandidateTargets.Add(
			FMath::Clamp(
				BaseTargetS - Offset,
				0.f,
				CandidateLaneLength
			)
		);
	}

	for (const float CandidateS : CandidateTargets)
	{
		float AdjustedS = -1.f;

		if (TryEvaluateObstacleInsertionAtS(
			CandidateLane,
			CandidateS,
			SafetyStuckAlpha,
			AdjustedS))
		{
			const float MaxAheadAllowedCm = GetMaxObstacleInsertionAheadCm(InDistanceToObstacleCm);
			const float MaxBehindAllowedCm = FMath::Max(250.f, VehicleLengthCm * 0.40f);

			// Si el hueco aceptado queda demasiado por delante, lo descartamos
			// y seguimos probando otro CandidateS.
			if (AdjustedS > CandidateCurrentS + MaxAheadAllowedCm)
			{
				if (bDebugObstacleAvoidance)
				{
					UE_LOG(LogTemp, Warning,
						TEXT("[%s] TryObstacleLaneCandidate SKIP TOO_FAR_AHEAD | Lane=%s | CandidateCurrentS=%.1f | AdjustedS=%.1f | MaxAhead=%.1f | DistObstacle=%.1f"),
						*GetName(),
						*GetNameSafe(CandidateLane),
						CandidateCurrentS,
						AdjustedS,
						MaxAheadAllowedCm,
						InDistanceToObstacleCm
					);
				}

				continue;
			}

			if (AdjustedS < CandidateCurrentS - MaxBehindAllowedCm)
			{
				if (bDebugObstacleAvoidance)
				{
					UE_LOG(LogTemp, Warning,
						TEXT("[%s] TryObstacleLaneCandidate SKIP TOO_FAR_BEHIND | Lane=%s | CandidateCurrentS=%.1f | AdjustedS=%.1f | MaxBehind=%.1f | DistObstacle=%.1f"),
						*GetName(),
						*GetNameSafe(CandidateLane),
						CandidateCurrentS,
						AdjustedS,
						MaxBehindAllowedCm,
						InDistanceToObstacleCm
					);
				}

				continue;
			}

			OutTargetS = AdjustedS;

			if (bDebugObstacleAvoidance)
			{
				UE_LOG(LogTemp, Warning,
					TEXT("[%s] TryObstacleLaneCandidate TRUE SEARCH_SLOT | Lane=%s | BaseS=%.1f | CandidateS=%.1f | AdjustedS=%.1f | Stuck=%.2f"),
					*GetName(),
					*GetNameSafe(CandidateLane),
					BaseTargetS,
					CandidateS,
					AdjustedS,
					SafetyStuckAlpha
				);
			}

			return true;
		}
	}
	return false;
}

bool ATrafficCar::TryAvoidObstacleByLaneChange(float InDistanceToObstacleCm)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, TryAvoidObstacleByLaneChange);
	if (!IsObstacleAvoidanceAllowed())
	{
		return false;
	}

	if (InDistanceToObstacleCm > ObstacleAvoidanceStartCm)
	{
		return false;
	}

	ASplineRoad* Candidates[2] =
	{
		SplineActor ? SplineActor->LeftParallel : nullptr,
		SplineActor ? SplineActor->RightParallel : nullptr
	};

	ASplineRoad* BestLane = nullptr;
	float BestTargetS = -1.f;

	for (ASplineRoad* Candidate : Candidates)
	{
		if (!Candidate)
		{
			continue;
		}

		float CandidateS = -1.f;

		// IMPORTANTE:
		// Ahora pasamos también InDistanceToObstacleCm para que
		// TryObstacleLaneCandidate pueda calcular un punto de inserción
		// más realista según lo cerca que esté el coche del obstáculo.
		if (TryObstacleLaneCandidate(Candidate, InDistanceToObstacleCm, CandidateS))
		{
			BestLane = Candidate;
			BestTargetS = CandidateS;

			if (ObstacleQueueIndex == 0)
			{
				break;
			}
		}
	}

	if (!BestLane)
	{
		if (bDebugObstacleAvoidance)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[%s] Obstacle ahead but no safe lane change found | Dist=%.1f | QueueIndex=%d"),
				*GetName(),
				InDistanceToObstacleCm,
				ObstacleQueueIndex
			);
		}

		return false;
	}

	float FinalCommittedTargetS = BestTargetS;
	bool bCommitted = CommitLaneChange(BestLane, BestTargetS);

	if (!bCommitted && ObstacleQueueIndex == 0 && BestLane && BestLane->Spline)
	{
		const float LaneLen = BestLane->Spline->GetSplineLength();
		const float RetryStepCm = FMath::Max(650.f, VehicleLengthCm * 1.25f);

		const float RetryOffsets[] =
		{
			-RetryStepCm,
			RetryStepCm,
			-RetryStepCm * 2.f,
			RetryStepCm * 2.f,
			-RetryStepCm * 3.f,
			RetryStepCm * 3.f
		};

		for (const float Offset : RetryOffsets)
		{
			const float RetryTargetS =
				FMath::Clamp(
					BestTargetS + Offset,
					0.f,
					LaneLen
				);

			if (FMath::Abs(RetryTargetS - BestTargetS) < 1.f)
			{
				continue;
			}

			float ValidatedRetryS = -1.f;

			const bool bRetryStillSafe =
				TryEvaluateObstacleInsertionAtS(
					BestLane,
					RetryTargetS,
					0.20f,
					ValidatedRetryS
				);

			if (!bRetryStillSafe)
			{
				continue;
			}

			const float BestLaneCurrentS =
				GetCachedDistanceAlongSpline(BestLane->Spline);

			const float RetryMaxAheadAllowedCm = GetMaxObstacleInsertionAheadCm(InDistanceToObstacleCm);
			const float RetryMaxBehindAllowedCm = FMath::Max(250.f, VehicleLengthCm * 0.40f);

			if (ValidatedRetryS > BestLaneCurrentS + RetryMaxAheadAllowedCm)
			{
				continue;
			}

			if (ValidatedRetryS < BestLaneCurrentS - RetryMaxBehindAllowedCm)
			{
				continue;
			}

			if (CommitLaneChange(BestLane, ValidatedRetryS))
			{
				bCommitted = true;
				FinalCommittedTargetS = ValidatedRetryS;
				break;
			}
		}
	}

	if (bDebugObstacleAvoidance)
	{
		if (bCommitted)
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[%s] Obstacle avoidance lane change COMMITTED -> %s | TargetS=%.1f | OriginalTargetS=%.1f | DistObstacle=%.1f | QueueIndex=%d"),
				*GetName(),
				*GetNameSafe(BestLane),
				FinalCommittedTargetS,
				BestTargetS,
				InDistanceToObstacleCm,
				ObstacleQueueIndex
			);
		}
		else
		{
			UE_LOG(LogTemp, Warning,
				TEXT("[%s] Obstacle avoidance candidate found BUT COMMIT FAILED -> %s | TargetS=%.1f | DistObstacle=%.1f | QueueIndex=%d"),
				*GetName(),
				*GetNameSafe(BestLane),
				BestTargetS,
				InDistanceToObstacleCm,
				ObstacleQueueIndex
			);
		}
	}

	return bCommitted;
}

bool ATrafficCar::FindObstacleAheadOnLane(const ASplineRoad* Lane, float CurrentS, float LookAheadCm, float& OutDistanceCm, float& OutStopDistanceCm) const
{
	OutDistanceCm = BIG_NUMBER;
	OutStopDistanceCm = BIG_NUMBER;

	if (!Lane || !GetWorld())
	{
		return false;
	}

	UGameInstance* GI = GetWorld()->GetGameInstance();
	if (!GI)
	{
		return false;
	}

	URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>();
	if (!Net)
	{
		return false;
	}

	FTrafficLaneObstacle Obstacle;
	if (!Net->GetNearestObstacleAhead(Lane, CurrentS, LookAheadCm, Obstacle, OutDistanceCm))
	{
		return false;
	}

	OutStopDistanceCm = FMath::Max(0.f, OutDistanceCm - Obstacle.StopBeforeObstacleCm);
	return true;
}

bool ATrafficCar::IsPendingLaneBlockedByObstacle(float& OutDistanceCm) const
{
	OutDistanceCm = BIG_NUMBER;

	if (LaneChangeState != ELaneChangeState::Changing)
	{
		return false;
	}

	if (!PendingTargetLane || !PendingTargetLane->Spline)
	{
		return false;
	}

	const float TargetS =
		GetCachedDistanceAlongSpline(PendingTargetLane->Spline);

	float StopDistance = BIG_NUMBER;

	return FindObstacleAheadOnLane(
		PendingTargetLane,
		TargetS,
		ObstacleLookAheadCm,
		OutDistanceCm,
		StopDistance
	);
}

void ATrafficCar::RegisterSelfAsObstacle()
{
	if (!GetWorld() || !SplineActor || !SplineActor->Spline)
	{
		return;
	}

	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);

	if (UGameInstance* GI = GetWorld()->GetGameInstance())
	{
		if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
		{
			Net->RegisterObstacle(
				this,
				SplineActor,
				MyS,
				BreakdownObstacleRadiusCm,
				BreakdownStopBeforeObstacleCm
			);
		}
	}
}

void ATrafficCar::UnregisterSelfAsObstacle()
{
	if (!GetWorld())
	{
		return;
	}

	if (UGameInstance* GI = GetWorld()->GetGameInstance())
	{
		if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
		{
			Net->UnregisterObstacle(this);
		}
	}
}

bool ATrafficCar::HasObstacleAvoidancePriority(float ObstacleDistCm) const
{
	if (!SplineActor || !SplineActor->Spline || !SplineActor->VehicleList || !GetWorld())
	{
		return true;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	const float MyS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	const TArray<ATrafficCar*>& AllCars = RegistryCarsOnLane(this, SplineActor);

	int32 CarsCloserToObstacle = 0;

	for (AActor* Actor : AllCars)
	{
		const ATrafficCar* Other = Cast<ATrafficCar>(Actor);
		if (!Other || Other == this)
		{
			continue;
		}

		if (!Other->IsPoolActive())
		{
			continue;
		}

		if (Other->SplineActor != SplineActor)
		{
			continue;
		}

		if (!Other->bHasObstacleAhead)
		{
			continue;
		}

		const float OtherS =
			Other->GetCachedDistanceAlongSpline(SplineActor->Spline);

		// Si otro coche está delante de mí en el mismo carril,
		// y también está afectado por el obstáculo, tiene prioridad.
		if (OtherS > MyS)
		{
			const float DistAhead = OtherS - MyS;

			if (DistAhead <= ObstacleQueueSpacingCm * 4.f)
			{
				CarsCloserToObstacle++;
			}
		}
	}

	if (CarsCloserToObstacle == 0)
	{
		return true;
	}

	const float WaitTime = Now - ObstacleAvoidanceFirstSeenTime;

	// Evita bloqueo infinito:
	// si llevo demasiado esperando, puedo saltarme la prioridad.
	return WaitTime >= ObstacleMaxQueueBypassWaitSec;
}

int32 ATrafficCar::GetObstacleQueueIndex(float ObstacleDistCm) const
{
	if (!SplineActor || !SplineActor->Spline || !GetWorld())
	{
		return 0;
	}

	const float MyS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	int32 Index = 0;

	const TArray<ATrafficCar*>& Cars = RegistryCarsOnLane(this, SplineActor);

	for (AActor* Actor : Cars)
	{
		const ATrafficCar* Other = Cast<ATrafficCar>(Actor);
		if (!Other || Other == this)
		{
			continue;
		}

		if (!Other->IsPoolActive())
		{
			continue;
		}

		if (Other->SplineActor != SplineActor)
		{
			continue;
		}

		if (!Other->bHasObstacleAhead)
		{
			continue;
		}

		const float OtherS =
			Other->GetCachedDistanceAlongSpline(SplineActor->Spline);

		// Si el otro coche está delante de mí, está más cerca del obstáculo.
		if (OtherS > MyS)
		{
			const float DistAhead = OtherS - MyS;

			if (DistAhead <= ObstacleQueueMaxLookBehindCm)
			{
				Index++;
			}
		}
	}

	return Index;
}

/*bool ATrafficCar::CanAttemptObstacleLaneChange(float ObstacleDistCm) const
{
	if (!GetWorld())
	{
		return false;
	}

	if (ObstacleDistCm > ObstacleAvoidanceStartCm)
	{
		return false;
	}

	const int32 QueueIndex = GetObstacleQueueIndex(ObstacleDistCm);

	const int32 MaxRealisticActiveQueueIndex = FMath::Clamp(ObstacleMaxActiveQueueIndex, 1, 4);

	// No sale toda la cola.
	// Salen como máximo los primeros coches, en oleada pequeña.
	if (QueueIndex > MaxRealisticActiveQueueIndex)
	{
		return false;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	const float WaitTime =
		ObstacleAvoidanceFirstSeenTime > -BIG_NUMBER * 0.5f
		? Now - ObstacleAvoidanceFirstSeenTime
		: 0.f;

	const bool bStoppedOrCrawling = GetForwardSpeedKmh() < 2.5f;

	const float QueueDelaySec =
		QueueIndex == 0
		? 0.0f
		: (bStoppedOrCrawling
			? 0.05f + QueueIndex * 0.10f
			: 0.15f + QueueIndex * 0.18f);

	if (WaitTime < QueueDelaySec)
	{
		return false;
	}

	// Los coches que no son cabeza no deberían empezar la maniobra
	// desde demasiado lejos del obstáculo.
	if (QueueIndex > 0 &&
		ObstacleDistCm > ObstacleMandatoryAvoidanceDistanceCm)
	{
		return false;
	}

	if (SplineActor && SplineActor->Spline && VehicleLeader)
	{
		const ATrafficCar* LeaderCar = Cast<ATrafficCar>(VehicleLeader);

		if (LeaderCar &&
			LeaderCar->LaneChangeState == ELaneChangeState::Changing)
		{
			return false;
		}

		float GapCm = BIG_NUMBER;

		const bool bHasLeaderGap =
			IsLeaderUsable(SplineActor->Spline, VehicleLeader, GapCm);

		const float RequiredReleaseGapCm =
			bStoppedOrCrawling
			? (
				QueueIndex == 0
				? FMath::Max(400.f, VehicleLengthCm * 0.85f)
				: FMath::Max(
					550.f + QueueIndex * 120.f,
					VehicleLengthCm * (1.10f + QueueIndex * 0.12f)
				)
			)
			: (
				QueueIndex == 0
				? FMath::Max(520.f, VehicleLengthCm * 1.05f)
				: FMath::Max(
					700.f + QueueIndex * 180.f,
					VehicleLengthCm * (1.35f + QueueIndex * 0.18f)
				)
			);

		if (bHasLeaderGap && GapCm < RequiredReleaseGapCm)
		{
			return false;
		}
	}

	return true;
}*/

bool ATrafficCar::CanAttemptObstacleLaneChange(float ObstacleDistCm) const
{
	if (!GetWorld())
	{
		return false;
	}

	if (ObstacleDistCm > ObstacleAvoidanceStartCm)
	{
		return false;
	}

	const int32 QueueIndex = GetObstacleQueueIndex(ObstacleDistCm);

	// Permitimos como máximo los primeros coches de la cola.
	// Si en BP pones 4, podrán intentarlo los índices 0,1,2,3,4.
	const int32 MaxRealisticActiveQueueIndex =
		FMath::Clamp(ObstacleMaxActiveQueueIndex, 1, 4);

	if (QueueIndex > MaxRealisticActiveQueueIndex)
	{
		return false;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	const float WaitTime =
		ObstacleAvoidanceFirstSeenTime > -BIG_NUMBER * 0.5f
		? Now - ObstacleAvoidanceFirstSeenTime
		: 0.f;

	const bool bStoppedOrCrawling = GetForwardSpeedKmh() < 3.0f;

	// Más punch:
	// - cabeza de cola: inmediato
	// - segundo/tercero/cuarto: salen antes, pero escalonados
	const float QueueDelaySec =
		QueueIndex == 0
		? 0.0f
		: (bStoppedOrCrawling
			? 0.03f + QueueIndex * 0.07f
			: 0.10f + QueueIndex * 0.12f);

	if (WaitTime < QueueDelaySec)
	{
		return false;
	}

	// Los coches que no son cabeza no deberían empezar desde demasiado lejos.
	if (QueueIndex > 0 &&
		ObstacleDistCm > ObstacleMandatoryAvoidanceDistanceCm)
	{
		return false;
	}

	// Si el líder está cruzando justo ahora, esperamos.
	// Pero NO bloqueamos porque el líder esté en cooldown o casi parado,
	// porque eso hace que la cola se quede demasiado pasiva.
	if (SplineActor && SplineActor->Spline && VehicleLeader)
	{
		const ATrafficCar* LeaderCar = Cast<ATrafficCar>(VehicleLeader);

		if (LeaderCar &&
			LeaderCar->LaneChangeState == ELaneChangeState::Changing)
		{
			return false;
		}

		float GapCm = BIG_NUMBER;

		const bool bHasLeaderGap =
			IsLeaderUsable(SplineActor->Spline, VehicleLeader, GapCm);

		// Antes esto era bastante conservador.
		// Ahora solo bloqueamos si está realmente pegado.
		const float RequiredReleaseGapCm =
			bStoppedOrCrawling
			? (
				QueueIndex == 0
				? FMath::Max(360.f, VehicleLengthCm * 0.75f)
				: FMath::Max(
					420.f + QueueIndex * 90.f,
					VehicleLengthCm * (0.90f + QueueIndex * 0.10f)
				)
			)
			: (
				QueueIndex == 0
				? FMath::Max(450.f, VehicleLengthCm * 0.95f)
				: FMath::Max(
					560.f + QueueIndex * 130.f,
					VehicleLengthCm * (1.10f + QueueIndex * 0.14f)
				)
			);

		if (bHasLeaderGap && GapCm < RequiredReleaseGapCm)
		{
			return false;
		}
	}

	return true;
}

AActor* ATrafficCar::GetCurrentObstacleAhead(
	float& OutObstacleDistCm,
	float& OutObstacleStopDistCm) const
{
	OutObstacleDistCm = BIG_NUMBER;
	OutObstacleStopDistCm = BIG_NUMBER;

	if (!SplineActor || !SplineActor->Spline || !GetWorld())
	{
		return nullptr;
	}

	UGameInstance* GI = GetWorld()->GetGameInstance();
	if (!GI)
	{
		return nullptr;
	}

	URoadNetworkSubsystem* Net =
		GI->GetSubsystem<URoadNetworkSubsystem>();

	if (!Net)
	{
		return nullptr;
	}

	const float CurrentS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	FTrafficLaneObstacle Obstacle;
	float LocalDistanceToObstacleCm = BIG_NUMBER;

	const bool bFound =
		Net->GetNearestObstacleAhead(
			SplineActor,
			CurrentS,
			ObstacleLookAheadCm,
			Obstacle,
			LocalDistanceToObstacleCm);

	if (!bFound || !Obstacle.ObstacleActor.IsValid())
	{
		return nullptr;
	}

	OutObstacleDistCm = LocalDistanceToObstacleCm;

	OutObstacleStopDistCm = FMath::Max(0.f, LocalDistanceToObstacleCm - Obstacle.StopBeforeObstacleCm);
	return Obstacle.ObstacleActor.Get();
}

bool ATrafficCar::FindLaneClosureAhead(
	float& OutDistanceToClosureCm,
	float& OutStopDistanceCm) const
{
	OutDistanceToClosureCm = BIG_NUMBER;
	OutStopDistanceCm = BIG_NUMBER;

	if (!SplineActor || !SplineActor->Spline)
	{
		return false;
	}

	const float MyS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	float ClosureS = -1.f;

	const bool bHasClosure =
		SplineActor->GetNearestClosureAhead(
			MyS,
			ObstacleLookAheadCm,
			OutDistanceToClosureCm,
			ClosureS
		);

	if (!bHasClosure)
	{
		return false;
	}

	OutStopDistanceCm =
		FMath::Max(
			0.f,
			OutDistanceToClosureCm - StopMarginCm
		);

	return true;
}
