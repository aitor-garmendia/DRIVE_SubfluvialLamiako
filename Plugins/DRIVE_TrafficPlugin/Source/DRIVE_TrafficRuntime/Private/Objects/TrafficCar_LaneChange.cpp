// ATrafficCar -- Cambios de carril e incorporaciones (merge).
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Objects/TrafficLog.h"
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

bool ATrafficCar::ShouldConsiderLaneChange() const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ShouldConsiderLaneChange);
	if (SplineActor && (SplineActor->bIsRoundaboutApproach || SplineActor->bIsRoundaboutRing || SplineActor->bIsRoundaboutExit))
	{
		return false;
	}

	if (IsInIntersectionProtectionZone())
	{
		return false;
	}

	if (IsHeavyVehicle())
	{
		return false;
	}

	if (bDisableLaneChangeOnIntersectionApproach && SplineActor)
	{
		if (SplineActor->bIsIntersectionApproach)
		{
			const float DistToEnd = GetDistanceToIntersection();
			const float BlockDist = FMath::Max(200.f, IntersectionLaneChangeBlockCm);
			if (DistToEnd <= BlockDist)
			{
				return false;
			}
		}

		if (SplineActor->bIsIntersectionExit)
		{
			return false;
		}
	}

    if (!bEnableLaneChange || !MoveComp || !SplineActor || !SplineActor->Spline)
    {
        return false;
    }

    if (LaneChangeState != ELaneChangeState::None)
    {
        return false;
    }

    if (!VehicleLeader)
    {
        return false;
    }

    float GapCm = 0.f;
    if (!IsLeaderUsable(SplineActor->Spline, VehicleLeader, GapCm))
    {
        return false;
    }

    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
    if (Now - SpawnTime < SpawnGraceTime)
    {
        return false;
    }

    const float VLead = GetVehicleSpeed_Cmps(VehicleLeader);
    const float VMe   = GetForwardSpeedCmps();

    if (VLead >= VMe - 20.f)
    {
        return false;
    }

    const float DeficitCmps = VMe - VLead;
    const float DeficitThreshold = IncentiveThreshold_ms * 60.f;

    if (DeficitCmps < DeficitThreshold)
    {
        return false;
    }

    // Distancia hasta el final del carril actual
    const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
    const float LaneLength = SplineActor->Spline->GetSplineLength();
    const float DistToEnd = FMath::Max(0.f, LaneLength - MyS);

    const float MySpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());
    const float DesiredGapCm = MinGapCm + MySpeedCmps * DesiredHeadwaySec;
    float AllowedGapForLaneChange = DesiredGapCm * 2.2f;

    const bool bForcedMergeLane =
		SplineActor &&
		SplineActor->bIsForcedMergeLane &&
		SplineActor->MergeTargetLane != nullptr;

	const float UrgencyDist = 2000.f;
	if (bForcedMergeLane && DistToEnd < UrgencyDist)
	{
		AllowedGapForLaneChange = DesiredGapCm * 4.0f;
	} else {
		AllowedGapForLaneChange = DesiredGapCm * 2.2f;
	}

    const bool bResult = GapCm < AllowedGapForLaneChange;
    return bResult;
}

bool ATrafficCar::IsSafeAndUseful(const ASplineRoad* TargetLane, float& OutGain_ms, float& OutS_Target, bool* OutSafeFront, bool* OutSafeBack, bool* OutBackComfortOK, float* Out_tF, float* Out_tB) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, IsSafeAndUseful);
	if (IsInIntersectionProtectionZone())
	{
		return false;
	}

	OutGain_ms = 0.f;
	OutS_Target = -1.f;

	if (OutSafeFront)     *OutSafeFront = false;
	if (OutSafeBack)      *OutSafeBack = false;
	if (OutBackComfortOK) *OutBackComfortOK = false;
	if (Out_tF)           *Out_tF = NAN;
	if (Out_tB)           *Out_tB = NAN;

	if (!TargetLane || !TargetLane->Spline || !TargetLane->VehicleList || !MoveComp || !SplineActor || !SplineActor->Spline)
		return false;

	UWorld* World = GetWorld();
	if (!World)
		return false;

	const float Now = World->TimeSeconds;
	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);

	const bool bForcedMergeCase =
		SplineActor &&
		SplineActor->bIsForcedMergeLane &&
		SplineActor->MergeTargetLane == TargetLane;

	// IMPORTANTE: el merge forzado NO debe bloquearse por cooldown
	if (!bForcedMergeCase)
	{
		const float EffectiveCooldown = FMath::Min(LaneChangeCooldownSec, 0.25f);
		if ((Now - LastLaneChangeWorldTime) < EffectiveCooldown)
		{
			return false;
		}

		if (FMath::IsFinite(LastLaneChangeS) && FMath::Abs(MyS - LastLaneChangeS) < MinDistBetweenChangesCm)
			return false;
	}

	const float LaneLen = TargetLane->Spline->GetSplineLength();
	const float MyHalfLen = VehicleLengthCm * 0.5f;

	auto ForwardDelta = [&](float FromS, float ToS, float Len) -> float
	{
		float D = ToS - FromS;
		if (D < 0.f) D += Len;
		return D;
	};

	auto ClampS = [&](float S, float Len) -> float
	{
		if (Len <= 0.f)
		{
			return 0.f;
		}

		while (S < 0.f)
		{
			S += Len;
		}

		while (S >= Len)
		{
			S -= Len;
		}

		return S;
	};

	auto CircularAbsDelta = [&](float A, float B, float Len) -> float
	{
		if (Len <= 0.f)
		{
			return FMath::Abs(A - B);
		}

		const float D = FMath::Abs(ClampS(A, Len) - ClampS(B, Len));
		return FMath::Min(D, Len - D);
	};

	//////////

	float Tfront = T_Front;
	float Tback = T_Back;
	float Tmerge = T_Merge;
	float Dmin = D_Min_cm;

	/*float ObstacleUrgencyAlpha = 0.f;

	if (bMandatoryObstacleAvoidance && DistanceToObstacleCm < ObstacleUrgencyDistanceCm)
	{
		ObstacleUrgencyAlpha =
			1.f - FMath::Clamp(
				DistanceToObstacleCm / ObstacleUrgencyDistanceCm,
				0.f,
				1.f
			);
	}*/

	if (!bForcedMergeCase)
	{
		Tfront = Normal_T_Front;
		Tback = Normal_T_Back;
		Tmerge = Normal_T_Merge;
		Dmin = Normal_D_Min_cm;

		// PRIORIDAD POR OBSTÁCULO
		/*if (bMandatoryObstacleAvoidance)
		{
			Tfront = FMath::Lerp(Tfront, Tfront * 0.65f, ObstacleUrgencyAlpha);
			Tback  = FMath::Lerp(Tback,  Tback  * 0.70f, ObstacleUrgencyAlpha);

			Dmin = FMath::Lerp(
				Dmin,
				Dmin * 0.70f,
				ObstacleUrgencyAlpha
			);
		}*/
	}

	const float v_me_abs = FMath::Max(1.f, GetForwardSpeedCmps());

	const float lookAhead = FMath::Clamp(v_me_abs * (Tmerge + 0.25f) + 500.f, 350.f, 1400.f);
	const FVector P_ahead = GetActorLocation() + GetActorForwardVector() * lookAhead;
	const float inputKey = TargetLane->Spline->FindInputKeyClosestToWorldLocation(P_ahead);
	const float S_Target = TargetLane->Spline->GetDistanceAlongSplineAtSplineInputKey(inputKey);

	OutS_Target = S_Target;

	const bool bObstacleSafetyCase = bMandatoryObstacleAvoidance || bHasObstacleAhead;

	const float CurrentProjectedTargetS = GetCachedDistanceAlongSpline(TargetLane->Spline);

	const float PlannedOccupancyWindowCm =
		bForcedMergeCase
		? FMath::Max(900.f, VehicleLengthCm * 2.00f)
		: (bObstacleSafetyCase
			? FMath::Max(1050.f, VehicleLengthCm * 2.25f)
			: FMath::Max(1650.f, VehicleLengthCm * 3.40f));

	const float CurrentOccupancyWindowCm =
		bForcedMergeCase
		? FMath::Max(850.f, VehicleLengthCm * 1.90f)
		: (bObstacleSafetyCase
			? FMath::Max(1150.f, VehicleLengthCm * 2.45f)
			: FMath::Max(1750.f, VehicleLengthCm * 3.60f));

	if (IsTargetLaneSegmentOccupied(TargetLane, S_Target, PlannedOccupancyWindowCm))
	{
		return false;
	}

	if (IsTargetLaneSegmentOccupied(TargetLane, CurrentProjectedTargetS, CurrentOccupancyWindowCm))
	{
		return false;
	}

	const float kappa = LocalCurvatureApprox(TargetLane->Spline, S_Target, 60.f);
	if (kappa > KappaMax)
    {
        return false;
    }
	const float remaining = SplineActor->Spline->GetSplineLength() - MyS;

	
	if (bForcedMergeCase)
	{
		Tfront += 0.08f;
		Tback += 0.05f;
		Dmin += 30.f;
	}
	else {
		Tfront += 0.20f;
		Tback += 0.18f;
		Dmin += 90.f;
	}

	if (remaining < 2000.f)
	{
		Tfront = FMath::Max(0.6f, Tfront - 0.2f);
		Tback = FMath::Max(0.5f, Tback - 0.1f);
		Dmin = FMath::Max(150.f, Dmin - 60.f);
	}

	if (bForcedMergeCase)
	{
		Tfront += 0.0f;
		Tback += 0.0f;
		Dmin += VehicleLengthCm * 0.0005f;
	}

	const float LaneChangeReservationCm =
		bForcedMergeCase
		? FMath::Max(900.f, VehicleLengthCm * 2.00f)
		: (bObstacleSafetyCase
			? FMath::Max(1250.f, VehicleLengthCm * 2.55f)
			: FMath::Max(1900.f, VehicleLengthCm * 3.70f));

	const float ConflictWorldDistCm =
		bObstacleSafetyCase
		? FMath::Max(900.f, VehicleLengthCm * 2.00f)
		: FMath::Max(1300.f, VehicleLengthCm * 2.80f);

	{
		FTrafficCarList AllCars;
	GatherCarsAffectingLane(this, TargetLane, AllCars);

		for (AActor* Actor : AllCars)
		{
			const ATrafficCar* Other = Cast<ATrafficCar>(Actor);
			if (!Other || Other == this)
				continue;

			if (!Other->bPoolActive)
				continue;

			if (Other->LaneChangeState == ELaneChangeState::Changing &&
				Other->PendingTargetLane == TargetLane)
			{
				const float OtherTargetS = ClampS(Other->PendingTargetS, LaneLen);
				const float DistS = CircularAbsDelta(S_Target, OtherTargetS, LaneLen);

				if (DistS < LaneChangeReservationCm)
				{
					return false;
				}

				const float OtherWorldDist = FVector::Dist(Other->GetActorLocation(), GetActorLocation());
				if (OtherWorldDist < ConflictWorldDistCm)
				{
					return false;
				}
			}

			if (Other->bMergeReservationGranted && Other->ReservedMergeTargetS >= 0.f)
			{
				float DynamicReservation = LaneChangeReservationCm;

				if (TargetLane->LeftParallel && TargetLane->RightParallel)
				{
					DynamicReservation *= 1.25f; // carril central más conflictivo
				}

				const float DistS = CircularAbsDelta(
					S_Target,
					ClampS(Other->ReservedMergeTargetS, LaneLen),
					LaneLen);

				if (DistS < DynamicReservation)
				{
					return false;
				}
			}

			if (Other->bOwnsMergeSlot)
			{
				const float RefS =
					(Other->ReservedMergeTargetS >= 0.f)
					? ClampS(Other->ReservedMergeTargetS, LaneLen)
					: ClampS(Other->PendingTargetS, LaneLen);

				const float DistS = CircularAbsDelta(S_Target, RefS, LaneLen);
				if (DistS < LaneChangeReservationCm)
				{
					return false;
				}
			}

			if (Other->SplineActor == TargetLane)
			{
				float OtherS = -1.f;
				if (TargetLane->VehicleList->GetDistanceOf(const_cast<ATrafficCar*>(Other), OtherS))
				{
					const float OtherClampedS = ClampS(OtherS, LaneLen);
					const float DistPlannedS = CircularAbsDelta(S_Target, OtherClampedS, LaneLen);
					const float DistCurrentS = CircularAbsDelta(CurrentProjectedTargetS, OtherClampedS, LaneLen);

					const float OccupiedVehicleDistanceCm =
						bForcedMergeCase
						? VehicleLengthCm * 1.80f
						: (bObstacleSafetyCase
							? FMath::Max(1200.f, VehicleLengthCm * 2.45f)
							: FMath::Max(1450.f, VehicleLengthCm * 3.00f));

					if (DistPlannedS < OccupiedVehicleDistanceCm ||
						DistCurrentS < OccupiedVehicleDistanceCm)
					{
						return false;
					}
				}
			}
		}
	}

	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;
	TargetLane->VehicleList->GetNeighborsByDistance(S_Target, BackA, FrontA);

	const ATrafficCar* BackCar = Cast<ATrafficCar>(BackA);
	const ATrafficCar* FrontCar = Cast<ATrafficCar>(FrontA);

	if (!BackCar && !FrontCar)
    {
        if (OutSafeFront)     *OutSafeFront = true;
        if (OutSafeBack)      *OutSafeBack = true;
        if (OutBackComfortOK) *OutBackComfortOK = true;
        if (Out_tF)           *Out_tF = BIG_NUMBER;
        if (Out_tB)           *Out_tB = BIG_NUMBER;

        const float v_here = KmhToCmps(TargetSpeedKmh);
        const float v_there = EstimateTargetOnLane(TargetLane, S_Target);
        OutGain_ms = (v_there - v_here) / 100.f;

        const bool bAccept = bForcedMergeCase ? true: (OutGain_ms > UsefulGain_ms);

        return bAccept;
    }

	auto SOf = [&](const ATrafficCar* C) -> float
	{
		float s = -1.f;
		if (C && TargetLane->VehicleList->GetDistanceOf(const_cast<ATrafficCar*>(C), s))
			return s;
		return -1.f;
	};

	const float MyRearTargetS = ClampS(S_Target - MyHalfLen, LaneLen);
	const float MyFrontTargetS = ClampS(S_Target + MyHalfLen, LaneLen);

	bool SafeFront = true;
	float tF = BIG_NUMBER;

	if (FrontCar)
	{
		float FrontRearS = 0.f, FrontFrontS = 0.f;
		const bool bHaveFrontBounds =
			TargetLane->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(FrontCar), FrontRearS, FrontFrontS);

		const float s_front = SOf(FrontCar);

		if (bHaveFrontBounds && s_front >= 0.f)
		{
			FrontRearS = ClampS(FrontRearS, LaneLen);
			FrontFrontS = ClampS(FrontFrontS, LaneLen);

			const float gapFront = ForwardDelta(MyFrontTargetS, FrontRearS, LaneLen);
			const float d = gapFront - Dmin;

			if (d <= 0.f)
			{
				SafeFront = false;
				tF = 0.f;
			}
			else
			{
				const float v_me_lane =
					ProjectedSpeedOnSpline(TargetLane->Spline, S_Target, GetVelocity());

				const float v_front_lane = FrontCar->MoveComp
					? ProjectedSpeedOnSpline(TargetLane->Spline, s_front, FrontCar->GetVelocity())
					: 0.f;

				const float v_closure = v_me_lane - v_front_lane;

				if (v_closure > 1.f)
				{
					tF = d / v_closure;
					SafeFront = (tF > (Tfront + Tmerge));
				}
				else
				{
					tF = BIG_NUMBER;
					SafeFront = true;
				}
			}
		}
	}

	bool SafeBack = true;
	float tB = BIG_NUMBER;

	if (BackCar)
	{
		float BackRearS = 0.f, BackFrontS = 0.f;
		const bool bHaveBackBounds =
			TargetLane->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(BackCar), BackRearS, BackFrontS);

		const float s_back = SOf(BackCar);

		if (bHaveBackBounds && s_back >= 0.f)
		{
			BackRearS = ClampS(BackRearS, LaneLen);
			BackFrontS = ClampS(BackFrontS, LaneLen);

			const float gapBack = ForwardDelta(BackFrontS, MyRearTargetS, LaneLen);
			const float d = gapBack - Dmin;

			if (d <= 0.f)
			{
				SafeBack = false;
				tB = 0.f;
			}
			else
			{
				const float v_me_lane =
					ProjectedSpeedOnSpline(TargetLane->Spline, S_Target, GetVelocity());

				const float v_back_lane = BackCar->MoveComp
					? ProjectedSpeedOnSpline(TargetLane->Spline, s_back, BackCar->GetVelocity())
					: 0.f;

				const float v_closure = v_back_lane - v_me_lane;

				if (v_closure > 1.f)
				{
					tB = d / v_closure;
					SafeBack = (tB > (Tback + Tmerge));
				}
				else
				{
					tB = BIG_NUMBER;
					SafeBack = true;
				}
			}
		}
	}

	if (OutSafeFront) *OutSafeFront = SafeFront;
	if (OutSafeBack)  *OutSafeBack = SafeBack;
	if (Out_tF)       *Out_tF = tF;
	if (Out_tB)       *Out_tB = tB;

	if (!(SafeFront && SafeBack))
	{
		if (OutBackComfortOK) *OutBackComfortOK = true;
		return false;
	}

	bool BackComfortOK = true;

	if (BackCar)
	{
		float BackRearS = 0.f, BackFrontS = 0.f;
		const bool bHaveBackBounds =
			TargetLane->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(BackCar), BackRearS, BackFrontS);

		const float s_back = SOf(BackCar);

		if (bHaveBackBounds && s_back >= 0.f)
		{
			BackFrontS = ClampS(BackFrontS, LaneLen);

			const float gapBack = ForwardDelta(BackFrontS, MyRearTargetS, LaneLen);

			if (gapBack >= 0.f)
			{
				const float d0 = gapBack - Dmin;
				const float v_back_lane = BackCar->MoveComp
					? ProjectedSpeedOnSpline(TargetLane->Spline, s_back, BackCar->GetVelocity())
					: 0.f;

				const float dReq = v_back_lane * Tback;
				const float denom = FMath::Max(1.f, (Tmerge * Tmerge * 0.5f));
				const float need = (dReq - d0) / denom;

				BackComfortOK = (need <= AmaxBrake_cmps2);
			}
		}
	}

	if (OutBackComfortOK) *OutBackComfortOK = BackComfortOK;
	if (!BackComfortOK) return false;

	const float v_here = KmhToCmps(TargetSpeedKmh);
    const float v_there = EstimateTargetOnLane(TargetLane, S_Target);

    OutGain_ms = (v_there - v_here) / 100.f;

    if (FrontCar && FrontCar->MoveComp)
    {
        const float v_front = FMath::Max(0.f, FrontCar->GetForwardSpeedCmps());
        if (v_here > v_front)
        {
            OutGain_ms -= 0.25f;
        }
    }

    const bool bSafeEnough = SafeFront && SafeBack && BackComfortOK;
    const bool bUseful = (OutGain_ms > UsefulGain_ms);
    const bool bAccept = bForcedMergeCase ? bSafeEnough: (bSafeEnough && bUseful);

    return bAccept;
}

float ATrafficCar::EstimateTargetOnLane(const ASplineRoad* TargetLane, float S_Target) const
{
	if (!TargetLane || !TargetLane->Spline || !TargetLane->VehicleList)
		return KmhToCmps(TargetSpeedKmh);

	const float v_free = KmhToCmps(FMath::Min(SpeedLimitKmh, MaxSpeedKmh));

	const float lenT = TargetLane->Spline->GetSplineLength();
	const float remT = lenT - S_Target;
	if (remT < 1000.f)
		return FMath::Min(v_free, KmhToCmps(10.f));

	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;
	TargetLane->VehicleList->GetNeighborsByDistance(S_Target, BackA, FrontA);

	const ATrafficCar* FrontCar = Cast<ATrafficCar>(FrontA);

	if (!FrontCar || !FrontCar->MoveComp)
		return v_free;

	float FrontRearS = 0.f, FrontFrontS = 0.f;
	if (!TargetLane->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(FrontCar), FrontRearS, FrontFrontS))
		return v_free;

	const float MyFrontTargetS = S_Target + VehicleLengthCm * 0.5f;
	/*float gap = FrontRearS - MyFrontTargetS;
	if (gap < 0.f)
		gap += lenT;*/

	const float v_front = FMath::Max(0.f, FrontCar->GetForwardSpeedCmps());

	float gap = FrontRearS - MyFrontTargetS;

	const bool bTargetLaneLoop =
		TargetLane &&
		TargetLane->VehicleList &&
		TargetLane->VehicleList->bLoopLane;

	if (gap < 0.f)
	{
		if (bTargetLaneLoop)
		{
			gap += lenT;
		}
		else
		{
			return FMath::Min(v_front, v_free * 0.45f);
		}
	}
	const float minGap = D_Min_cm + v_front * T_Front;

	if (gap < minGap)
		return FMath::Min(v_front, v_free * 0.8f);

	return FMath::Min(v_front * 1.05f, v_free);
}

bool ATrafficCar::CommitLaneChange(ASplineRoad* TargetLane, float S_Target, bool bGapChecked)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, CommitLaneChange);
	if (!TargetLane || !TargetLane->VehicleList || !TargetLane->Spline) return false;
	if (!SplineActor || !SplineActor->VehicleList || !SplineActor->Spline) return false;
	if (!IsLaneAlongside(TargetLane)) return false;

	ASplineRoad* FromLane = SplineActor;

	const float LaneLen = TargetLane->Spline->GetSplineLength();

	/*auto ClampS = [&](float S, float Len) -> float
	{
		if (Len <= 0.f) return 0.f;

		while (S < 0.f) S += Len;
		while (S >= Len) S -= Len;

		return S;
	};

	auto CircularAbsDelta = [&](float A, float B, float Len) -> float
	{
		if (Len <= 0.f) return FMath::Abs(A - B);

		const float D = FMath::Abs(ClampS(A, Len) - ClampS(B, Len));
		return FMath::Min(D, Len - D);
	};

	auto ForwardDelta = [&](float FromS, float ToS, float Len) -> float
	{
		if (Len <= 0.f) return FMath::Abs(ToS - FromS);

		float D = ClampS(ToS, Len) - ClampS(FromS, Len);

		if (D < 0.f)
		{
			D += Len;
		}

		return D;
	};*/

	const bool bTargetLaneLoop =
		TargetLane &&
		TargetLane->VehicleList &&
		TargetLane->VehicleList->bLoopLane;

	auto ClampS = [&](float S, float Len) -> float
	{
		if (Len <= 0.f)
		{
			return 0.f;
		}

		if (bTargetLaneLoop)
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

	auto CircularAbsDelta = [&](float A, float B, float Len) -> float
	{
		if (Len <= 0.f)
		{
			return FMath::Abs(A - B);
		}

		const float DA = ClampS(A, Len);
		const float DB = ClampS(B, Len);
		const float D = FMath::Abs(DA - DB);

		if (bTargetLaneLoop)
		{
			return FMath::Min(D, Len - D);
		}

		return D;
	};

	auto ForwardDelta = [&](float FromS, float ToS, float Len) -> float
	{
		if (Len <= 0.f)
		{
			return ToS - FromS;
		}

		const float A = ClampS(FromS, Len);
		const float B = ClampS(ToS, Len);

		float D = B - A;

		if (bTargetLaneLoop && D < 0.f)
		{
			D += Len;
		}

		return D;
	};

	const bool bForcedMergeCase =
		SplineActor &&
		SplineActor->bIsForcedMergeLane &&
		SplineActor->MergeTargetLane == TargetLane;

	const bool bObstacleCase = bHasObstacleAhead || bMandatoryObstacleAvoidance;

	const float ObstacleWaitTime =
		(bObstacleCase && GetWorld() && ObstacleAvoidanceFirstSeenTime > -BIG_NUMBER * 0.5f)
		? GetWorld()->GetTimeSeconds() - ObstacleAvoidanceFirstSeenTime
		: 0.f;

	const float ObstacleStuckAlpha =
		bObstacleCase
		? FMath::Clamp(
			(ObstacleWaitTime - FMath::Max(0.2f, ObstacleQueueBypassAfterSec)) /
			FMath::Max(0.75f, ObstacleMaxQueueBypassWaitSec),
			0.f,
			1.f)
		: 0.f;

		/////////////////////////////////////////////////////////////////

	const bool bIntoCenterLane =
		TargetLane &&
		TargetLane->LeftParallel != nullptr &&
		TargetLane->RightParallel != nullptr;


	const float CurrentProjectedTargetS =
		GetCachedDistanceAlongSpline(TargetLane->Spline);

	bool bDangerousLaneChangeMetric = false;
	float DangerousLaneChangeValue = BIG_NUMBER;
	// Incorporacion con el hueco ya aceptado: los margenes de abajo son los de un adelantamiento (13-28 m a 50 km/h)
	// y con trafico denso no se daban nunca.
	if (!bGapChecked)
	{

	const float CommitOccupancyWindowCm =
		bForcedMergeCase
		? FMath::Max(900.f, VehicleLengthCm * 2.00f)
		: (bObstacleCase
			? FMath::Max(950.f, VehicleLengthCm * 2.05f)
			: FMath::Max(1550.f, VehicleLengthCm * 3.20f));

	if (IsTargetLaneSegmentOccupied(TargetLane, S_Target, CommitOccupancyWindowCm))
	{
		return false;
	}

	if (IsTargetLaneSegmentOccupied(TargetLane, CurrentProjectedTargetS, CommitOccupancyWindowCm))
	{
		return false;
	}

	const float SafeObstacleStuckAlpha = FMath::Min(ObstacleStuckAlpha, 0.55f);

	const float ObstacleReservationCm =
		FMath::Lerp(
			FMath::Max(950.f, VehicleLengthCm * 1.95f),
			FMath::Max(650.f, VehicleLengthCm * 1.45f),
			SafeObstacleStuckAlpha
		);

	const float NormalReservationCm =
		bIntoCenterLane
		? FMath::Max(2100.f, VehicleLengthCm * 4.10f)
		: FMath::Max(1800.f, VehicleLengthCm * 3.50f);

	const float ReservationCm =
		bForcedMergeCase
		? FMath::Max(SplineActor->MergeReservationLengthCm, VehicleLengthCm * 1.4f)
		: (bObstacleCase
			? ObstacleReservationCm
			: NormalReservationCm);

	const TArray<ATrafficCar*>& AllCars = RegistryLaneActivityCars(this);

	for (AActor* Actor : AllCars)
	{
		ATrafficCar* Other = Cast<ATrafficCar>(Actor);
		if (!Other || Other == this) continue;
		if (!Other->bPoolActive) continue;

			if (bObstacleCase)
			{
				const bool bOtherChanging = Other->LaneChangeState == ELaneChangeState::Changing;

				const bool bOtherAffectsTargetLane =
					bOtherChanging &&
					(
						Other->PendingTargetLane == TargetLane ||
						Other->PreviousSpline == TargetLane ||
						Other->SplineActor == TargetLane
					);

				if (bOtherAffectsTargetLane)
				{
					const float WorldDist = FVector::Dist(Other->GetActorLocation(), GetActorLocation());
					const float RequiredWorldDist = FMath::Max(950.f, VehicleLengthCm * 1.85f);

					if (WorldDist < RequiredWorldDist)
					{
						return false;
					}

					if (Other->PendingTargetLane == TargetLane)
					{
						const float DistS =
							CircularAbsDelta(
								ClampS(S_Target, LaneLen),
								ClampS(Other->PendingTargetS, LaneLen),
								LaneLen
							);

						const float EmergencyReservationCm = FMath::Max(1000.f, VehicleLengthCm * 2.20f);

						if (DistS < EmergencyReservationCm)
						{
							return false;
						}
					}
				}

				// OJO: no hacemos continue.
				// Queremos que también pasen las comprobaciones normales de reservas.
			}

		if (Other->LaneChangeState == ELaneChangeState::Changing &&
			Other->PendingTargetLane == TargetLane)
		{
			const float DistS = CircularAbsDelta(
				ClampS(S_Target, LaneLen),
				ClampS(Other->PendingTargetS, LaneLen),
				LaneLen
			);

			if (DistS < ReservationCm)
			{
				return false;
			}
		}

		if (Other->bMergeReservationGranted && Other->ReservedMergeTargetS >= 0.f)
		{
			float EffectiveReservation = ReservationCm;

			if (bIntoCenterLane && !bObstacleCase)
			{
				EffectiveReservation *= 1.25f;
			}

			const float DistS = CircularAbsDelta(
				ClampS(S_Target, LaneLen),
				ClampS(Other->ReservedMergeTargetS, LaneLen),
				LaneLen
			);

			if (DistS < EffectiveReservation)
			{
				return false;
			}
		}

		if (Other->bOwnsMergeSlot)
		{
			const float RefS =
				(Other->ReservedMergeTargetS >= 0.f)
				? ClampS(Other->ReservedMergeTargetS, LaneLen)
				: ClampS(Other->PendingTargetS, LaneLen);

			const float DistS = CircularAbsDelta(
				ClampS(S_Target, LaneLen),
				RefS,
				LaneLen
			);

			if (DistS < ReservationCm)
			{
				return false;
			}
		}

		if (Other->LaneChangeState == ELaneChangeState::Changing)
		{
			const float WorldDist = FVector::Dist(
				Other->GetActorLocation(),
				GetActorLocation()
			);

			const float RequiredWorldDist =
				bObstacleCase
				? FMath::Max(850.f, VehicleLengthCm * 1.90f)
				: FMath::Max(1250.f, VehicleLengthCm * 2.75f);

			if (WorldDist < RequiredWorldDist)
			{
				return false;
			}
		}
	}

	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;

	TargetLane->VehicleList->GetNeighborsByDistance(
		S_Target,
		BackA,
		FrontA
	);

	ATrafficCar* BackCar = Cast<ATrafficCar>(BackA);
	ATrafficCar* FrontCar = Cast<ATrafficCar>(FrontA);

	const float MyHalf = VehicleLengthCm * 0.5f;
	const float MyRearTargetS = ClampS(S_Target - MyHalf, LaneLen);
	const float MyFrontTargetS = ClampS(S_Target + MyHalf, LaneLen);

	const float MySpeedCmps =
		MoveComp ? FMath::Max(0.f, GetForwardSpeedCmps()) : 0.f;

	if (FrontCar && FrontCar->IsPoolActive())
	{
		float FrontRearS = 0.f;
		float FrontFrontS = 0.f;

		if (TargetLane->VehicleList->GetVehicleBounds(FrontCar, FrontRearS, FrontFrontS))
		{
			FrontRearS = ClampS(FrontRearS, LaneLen);

			const float GapFrontCm =
				ForwardDelta(MyFrontTargetS, FrontRearS, LaneLen);

			const float FrontSpeedCmps =
				FrontCar->MoveComp
				? FMath::Max(0.f, FrontCar->GetForwardSpeedCmps())
				: 0.f;

			const float ClosingCmps =
				FMath::Max(0.f, MySpeedCmps - FrontSpeedCmps);

			const float RelativeSpeedFactor =
				FMath::Clamp(ClosingCmps / 350.f, 0.f, 2.5f);

			const float RequiredFrontGapCm =
				bObstacleCase
				? (
					FMath::Lerp(
						FMath::Max(1450.f, VehicleLengthCm * 2.65f),
						FMath::Max(1050.f, VehicleLengthCm * 2.05f),
						SafeObstacleStuckAlpha
					)
					+ ClosingCmps * 0.75f
				)
				: FMath::Max(
					1300.f,
					VehicleLengthCm * 2.2f +
					MySpeedCmps * 1.f +
					ClosingCmps * 1.5f +
					RelativeSpeedFactor * 700.f
				);

			const float CommitFrontToleranceCm = bObstacleCase ? 80.f : 0.f;

			if (GapFrontCm + CommitFrontToleranceCm < RequiredFrontGapCm)
			{
				return false;
			}
			const float DangerousFrontGapCm =
				bObstacleCase
				? FMath::Max(1100.f, VehicleLengthCm * 2.1f)
				: FMath::Max(1600.f, VehicleLengthCm * 2.7f);

			if (GapFrontCm < DangerousFrontGapCm)
			{
				bDangerousLaneChangeMetric = true;
				DangerousLaneChangeValue =
					FMath::Min(DangerousLaneChangeValue, GapFrontCm);
			}
		}
	}

	if (BackCar && BackCar->IsPoolActive())
	{
		float BackRearS = 0.f;
		float BackFrontS = 0.f;

		if (TargetLane->VehicleList->GetVehicleBounds(BackCar, BackRearS, BackFrontS))
		{
			BackFrontS = ClampS(BackFrontS, LaneLen);

			const float GapBackCm = ForwardDelta(BackFrontS, MyRearTargetS, LaneLen);
			const float BackSpeedCmps = BackCar->MoveComp ? FMath::Max(0.f, BackCar->GetForwardSpeedCmps()): 0.f;
			const float ClosingCmps = FMath::Max(0.f, BackSpeedCmps - MySpeedCmps);
			const float RelativeRearFactor = FMath::Clamp(ClosingCmps / 350.f, 0.f, 2.5f);

			const float RequiredBackGapCm =
				bObstacleCase
				? (
					FMath::Lerp(
						FMath::Max(1350.f, VehicleLengthCm * 2.55f),
						FMath::Max(950.f, VehicleLengthCm * 2.00f),
						SafeObstacleStuckAlpha
					)
					+ ClosingCmps * 0.90f
					+ BackSpeedCmps * 0.10f
				)
				: FMath::Max(
					1700.f,
					VehicleLengthCm * 2.8f +
					BackSpeedCmps * 1.1f +
					ClosingCmps * 2.0f +
					RelativeRearFactor * 850.f
				);

			const float CommitBackToleranceCm = bObstacleCase ? 80.f : 0.f;

			if (GapBackCm + CommitBackToleranceCm < RequiredBackGapCm)
			{
				return false;
			}
			const float DangerousBackGapCm = bObstacleCase ? FMath::Max(1450.f, VehicleLengthCm * 2.5f): FMath::Max(2100.f, VehicleLengthCm * 3.4f);

			if (GapBackCm < DangerousBackGapCm)
			{
				bDangerousLaneChangeMetric = true;
				DangerousLaneChangeValue =
					FMath::Min(DangerousLaneChangeValue, GapBackCm);
			}
		}
	}

	}

	bCurrentLaneChangeByObstacle = bObstacleCase;

	if (bObstacleCase && GetWorld())
	{
		ObstacleLaunchUntil =
			GetWorld()->GetTimeSeconds() + ObstacleMergeLaunchHoldSec;
	}
	else
	{
		ObstacleLaunchUntil = -BIG_NUMBER;
	}

	PreviousSpline = SplineActor;
	PendingTargetLane = TargetLane;
	PendingTargetS = S_Target;

	bMergeReservationGranted = true;
	NotifyLaneActivity();
	ReservedMergeTargetS = S_Target;
	bOwnsMergeSlot = true;
	NotifyLaneActivity();
	MergeSlotAcquireTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	LastLaneChangeWorldTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	LastLaneChangeS = S_Target;

	LaneChangeProgress = 0.0f;
	LaneChangeStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	{
		const bool bForcedMergeStart =
			PreviousSpline && PreviousSpline->bIsForcedMergeLane && PreviousSpline->MergeTargetLane == TargetLane;
		ActiveLaneChangeDurationSec = ComputeLaneChangeDurationSec(TargetLane, bForcedMergeStart, bObstacleCase);
	}
	LaneChangeState = ELaneChangeState::Changing;
	NotifyLaneActivity();
	LaneChangeCooldown = LaneChangeCooldownSec;

	if (UWorld* World = GetWorld())
	{
		if (UGameInstance* GI = World->GetGameInstance())
		{
			if (UTrafficMetricsSubsystem* Metrics = GI->GetSubsystem<UTrafficMetricsSubsystem>())
			{
				Metrics->NotifyLaneChangeSuccess(
					this,
					FromLane,
					TargetLane
				);

				if (bDangerousLaneChangeMetric)
				{
					Metrics->NotifySafetyEvent(this, ETrafficSafetyEventType::DangerousLaneChange, DangerousLaneChangeValue, TEXT("Cambio de carril aceptado con hueco ajustado"), nullptr, TargetLane);
					Metrics->NotifySafetyEvent(this, ETrafficSafetyEventType::TooSmallLaneChangeGap, DangerousLaneChangeValue, TEXT("Hueco pequeno en carril destino durante cambio"), nullptr, TargetLane);
				}
			}
		}
	}

	return true;
}

void ATrafficCar::FinalizeLaneChange()
{
	if (!PendingTargetLane || !PendingTargetLane->VehicleList || !PendingTargetLane->Spline)
		return;

	if (!SplineActor || !SplineActor->VehicleList)
		return;

	SplineActor->VehicleList->UnregisterVehicle(this);
	bRegisteredInVehicleList = false;

	SplineActor = PendingTargetLane;

	const float SpeedMs = GetForwardSpeedMs();
	const float HalfLength = VehicleLengthCm * 0.5f;

	const float FinalS = GetCachedDistanceAlongSpline(SplineActor->Spline);

	CurrentLaneEnterTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	CurrentLaneEnterS = FinalS;

	SplineActor->VehicleList->RegisterVehicle(this, FinalS, SpeedMs, HalfLength, TrailerRearExtraCm);
	bRegisteredInVehicleList = true;

	SplineActor->VehicleList->UpdateAndSort();

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	SplineActor->VehicleList->GetNeighborsByDistance(FinalS, Pred, Succ);

	VehicleLeader = Cast<ATrafficCar>(Succ);

	if (!VehicleLeader)
	{
		VehicleLeader = Cast<ATrafficCar>(SplineActor->VehicleList->GetLeader(this));
	}

	const bool bWasObstacleAvoidance = bCurrentLaneChangeByObstacle;
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	ForcedPostTransitionLeader = VehicleLeader;

	ForcedPostTransitionLeaderUntil =
		GetWorld()
		? Now + (bWasObstacleAvoidance ? 0.25f : PostTransitionLeaderHoldSec)
		: -BIG_NUMBER;

	PostTransitionSafetyUntil =
		GetWorld()
		? Now + (bWasObstacleAvoidance ? ObstaclePostTransitionHoldSec : PostTransitionSafetyHoldSec)
		: -BIG_NUMBER;

	/*if (MoveComp)
	{
		MoveComp->SetThrottleInput(FMath::Max(MoveComp->GetThrottleInput(), 0.12f));
		MoveComp->SetBrakeInput(FMath::Min(MoveComp->GetBrakeInput(), 0.04f));
	}*/


	if (MoveComp)
	{
		float GapCm = BIG_NUMBER;
		float DvCmps = 0.f;
		float VMeCmps = 0.f;
		float VLeadCmps = 0.f;

		const bool bHasCloseLeader =
			SplineActor &&
			SplineActor->Spline &&
			VehicleLeader &&
			GetLeaderGapAndDv(
				SplineActor->Spline,
				VehicleLeader,
				GapCm,
				DvCmps,
				VMeCmps,
				VLeadCmps
			) &&
			GapCm < FMath::Max(1300.f, VehicleLengthCm * 2.6f);

		if (bHasCloseLeader)
		{
			// Sigue siendo necesario: si se ha metido detrás de alguien muy cerca,
			// no puede pegar acelerón.
			MoveComp->SetThrottleInput(0.f);
			MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), 0.45f));
		}
		else if (bWasObstacleAvoidance)
		{
			// Salida fluida desde cola por obstáculo.
			MoveComp->SetHandbrakeInput(false);
			MoveComp->SetBrakeInput(0.f);

			MoveComp->SetThrottleInput(FMath::Max(MoveComp->GetThrottleInput(), ObstacleMergeLaunchThrottle));
			SmoothedTargetSpeedCmps = FMath::Max(SmoothedTargetSpeedCmps, KmhToCmps(ObstacleMergeLaunchTargetKmh));
			TargetSpeedKmh = FMath::Max(TargetSpeedKmh, ObstacleMergeLaunchTargetKmh);
		}
		else
		{
			// Cambio normal: salida suave.
			MoveComp->SetThrottleInput(FMath::Max(MoveComp->GetThrottleInput(), 0.10f));
			MoveComp->SetBrakeInput(FMath::Min(MoveComp->GetBrakeInput(), 0.08f));
		}
	}

	LaneChangeProgress = 1.0f;
	LaneChangeState = ELaneChangeState::Cooldown;

	PreviousSpline = nullptr;
	PendingTargetLane = nullptr;
	PendingTargetS = -1.f;

	bMergeReservationGranted = false;
	ReservedMergeTargetS = -1.f;
	MergeConflictCar = nullptr;
	bOwnsMergeSlot = false;
	MergeSlotAcquireTime = -BIG_NUMBER;

	if (bDebugLaneChange)
	{
		UE_LOG(LogTrafficCar, Log, TEXT("Lane change finalized: Car=%s NewLane=%s"),
			*GetName(), *GetNameSafe(SplineActor));
	}
}

bool ATrafficCar::IsLaneChangeCooldownSatisfied(
	float NowSeconds,
	float LastLaneChangeWorldTime,
	float LaneChangeCooldownSec,
	float CurrentS,
	float LastLaneChangeS,
	float MinDistBetweenChangesCm
)
{
	if ((NowSeconds - LastLaneChangeWorldTime) < LaneChangeCooldownSec)
	{
		return false;
	}

	if (FMath::IsFinite(LastLaneChangeS) &&
		FMath::Abs(CurrentS - LastLaneChangeS) < MinDistBetweenChangesCm)
	{
		return false;
	}

	return true;
}

bool ATrafficCar::ShouldReturnToPreferredLane(ASplineRoad*& OutPreferredLane) const
{
	OutPreferredLane = nullptr;

	if (!bEnableReturnToPreferredLane || !SplineActor || !PreferredCruiseLane || !MoveComp)
	{
		return false;
	}

	if (SplineActor == PreferredCruiseLane)
	{
		return false;
	}

	if (!SplineActor->Spline || !PreferredCruiseLane->Spline || !PreferredCruiseLane->VehicleList)
	{
		return false;
	}

	// Si estoy en el carril izquierdo, no vuelvo al derecho inmediatamente.
	// Debo haber circulado un tiempo mínimo o una distancia mínima.
	const bool bCurrentLaneIsLeft =
		SplineActor->LaneSide == ETrafficLaneSide::LeftMost;

	if (bCurrentLaneIsLeft)
	{
		const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
		const float TimeOnCurrentLane =
			CurrentLaneEnterTime > -BIG_NUMBER * 0.5f
			? Now - CurrentLaneEnterTime
			: BIG_NUMBER;

		const float CurrentS =
			GetCachedDistanceAlongSpline(SplineActor->Spline);

		const float DistanceOnCurrentLane =
			CurrentLaneEnterS > -BIG_NUMBER * 0.5f
			? FMath::Max(0.f, CurrentS - CurrentLaneEnterS)
			: BIG_NUMBER;

		const bool bEnoughTime =
			TimeOnCurrentLane >= FMath::Max(0.f, ReturnToPreferredLaneMinTimeSec);

		const bool bEnoughDistance =
			DistanceOnCurrentLane >= FMath::Max(0.f, ReturnToPreferredLaneMinDistanceCm);

		// Se permite volver si cumple una de las dos:
		// o lleva suficiente tiempo, o ha recorrido suficiente distancia.
		if (!bEnoughTime && !bEnoughDistance)
		{
			return false;
		}
	}

	// Si no hay líder delante, puedo plantearme volver,
	// pero solo después de haber pasado el filtro de tiempo/distancia anterior.
	if (!VehicleLeader)
	{
		OutPreferredLane = PreferredCruiseLane;
		return true;
	}

	float GapCm = 0.f;
	if (IsLeaderUsable(SplineActor->Spline, VehicleLeader, GapCm))
	{
		const float MySpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());

		const float DesiredGapCm =
			MinGapCm +
			MySpeedCmps *
			DesiredHeadwaySec *
			FMath::Max(0.7f, ReturnHeadwayFactor);

		const bool bCurrentLaneIsLeftAgain =
			SplineActor->LaneSide == ETrafficLaneSide::LeftMost;

		const float RequiredFreeGapFactor =
			bCurrentLaneIsLeftAgain ? 1.8f : 2.8f;

		if (GapCm < DesiredGapCm * RequiredFreeGapFactor)
		{
			return false;
		}
	}


	const float PreferredS =
		GetCachedDistanceAlongSpline(PreferredCruiseLane->Spline);

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	PreferredCruiseLane->VehicleList->GetNeighborsByDistance(
		PreferredS,
		Pred,
		Succ
	);

	const ATrafficCar* BackCar = Cast<ATrafficCar>(Pred);
	const ATrafficCar* FrontCar = Cast<ATrafficCar>(Succ);

	const float MySpeedCmps = FMath::Max(0.f, GetForwardSpeedCmps());

	const float ExtraSafeGap =
		VehicleLengthCm +
		MySpeedCmps * 0.8f;

	if (FrontCar)
	{
		float FrontRearS = 0.f;
		float FrontFrontS = 0.f;

		if (PreferredCruiseLane->VehicleList->GetVehicleBounds(
			const_cast<ATrafficCar*>(FrontCar),
			FrontRearS,
			FrontFrontS))
		{
			const float MyFrontTargetS = PreferredS + VehicleLengthCm * 0.5f;
			const float GapFront = FrontRearS - MyFrontTargetS;

			if (GapFront < ExtraSafeGap)
			{
				return false;
			}
		}
	}

	if (BackCar)
	{
		float BackRearS = 0.f;
		float BackFrontS = 0.f;

		if (PreferredCruiseLane->VehicleList->GetVehicleBounds(
			const_cast<ATrafficCar*>(BackCar),
			BackRearS,
			BackFrontS))
		{
			const float MyRearTargetS = PreferredS - VehicleLengthCm * 0.5f;
			const float GapBack = MyRearTargetS - BackFrontS;

			const float BackSpeedCmps =
				BackCar->MoveComp
				? FMath::Max(0.f, BackCar->GetForwardSpeedCmps())
				: 0.f;

			const float RequiredBackGap =
				VehicleLengthCm +
				BackSpeedCmps * 1.0f;

			if (GapBack < RequiredBackGap)
			{
				return false;
			}
		}
	}

	OutPreferredLane = PreferredCruiseLane;
	return true;
}

bool ATrafficCar::IsApproachingForcedMerge(float& OutDistToEnd, ASplineRoad*& OutTargetLane) const
{
	OutDistToEnd = BIG_NUMBER;
	OutTargetLane = nullptr;

	if (!SplineActor || !SplineActor->Spline)
		return false;

	if (!SplineActor->bIsForcedMergeLane || !SplineActor->MergeTargetLane)
		return false;

	const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float Len = SplineActor->Spline->GetSplineLength();
	OutDistToEnd = FMath::Max(0.f, Len - S);

	if (OutDistToEnd > SplineActor->MergeDecisionStartCm)
		return false;

	OutTargetLane = SplineActor->MergeTargetLane;
	// Hasta que el otro carril no va al lado no hay nada que decidir: se sigue hacia el final (que ya frena por su cuenta).
	return (OutTargetLane && OutTargetLane->Spline && OutTargetLane->VehicleList && IsLaneAlongside(OutTargetLane));
}

bool ATrafficCar::IsYieldMergeLane() const
{
	const ASplineRoad* L = SplineActor;
	if (!L || !L->Spline || !L->bIsForcedMergeLane || !L->MergeTargetLane || !L->MergeTargetLane->Spline)
	{
		return false;
	}
	if (IsNewMergeModel())
	{
		return !IsMergeParallelLane(L, &YieldMergeStopS);
	}
	if (YieldMergeRoad.Get() == L)
	{
		return bYieldMergeRoad;
	}
	const USplineComponent* A = L->Spline;
	const USplineComponent* B = L->MergeTargetLane->Spline;
	const float Len = A->GetSplineLength();
	float Along = 0.f;
	for (float Back = 0.f; Back <= FMath::Min(Len, 6000.f); Back += 200.f)
	{
		const FVector P = A->GetLocationAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World);
		const float Key = B->FindInputKeyClosestToWorldLocation(P);
		const FVector Q = B->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
		const FVector DirA = A->GetDirectionAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World).GetSafeNormal2D();
		const FVector DirB = B->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).GetSafeNormal2D();
		if (FVector::Dist2D(P, Q) > 600.0 || FVector::DotProduct(DirA, DirB) < 0.93)
		{
			break;
		}
		Along = Back;
	}
	YieldMergeStopS = Len;
	for (float Back = 0.f; Back <= FMath::Min(Len - 300.f, 6000.f); Back += 50.f)
	{
		const FVector P = A->GetLocationAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World);
		// Antes de donde empieza el otro carril no se puede entrar en el.
		if (B->GetDistanceAlongSplineAtSplineInputKey(B->FindInputKeyClosestToWorldLocation(P)) < 150.f && Back > 0.f)
		{
			break;
		}
		YieldMergeStopS = Len - Back;
		if (FVector::Dist2D(P, B->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World)) >= 300.0)
		{
			break;
		}
	}
	YieldMergeRoad = L;
	bYieldMergeRoad = Along < 4000.f;
	YieldMergeCheckSec = YieldMergeWaitSec = -1.0;
	return bYieldMergeRoad;
}

bool ATrafficCar::IsYieldMergeClear() const
{
	if (IsNewMergeModel())
	{
		return bMergeGapOk;
	}
	UTrafficVehicleRegistrySubsystem* Registry = GetRegistry();
	const ASplineRoad* Target = SplineActor ? SplineActor->MergeTargetLane : nullptr;
	if (!Registry || !Target || !Target->Spline || !GetWorld())
	{
		return false;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (YieldMergeCheckSec >= 0.0 && Now - YieldMergeCheckSec < 0.15 && Now >= YieldMergeCheckSec)
	{
		return bYieldMergeClear;
	}
	YieldMergeCheckSec = Now;
	if (GetForwardSpeedCmps() > 150.f) { YieldMergeWaitSec = -1.0; }
	else if (YieldMergeWaitSec < 0.0) { YieldMergeWaitSec = Now; }
	// Con la espera se aceptan huecos algo menores.
	const float Patience = YieldMergeWaitSec < 0.0 ? 1.f : FMath::Lerp(1.f, 0.65f, FMath::Clamp((float)(Now - YieldMergeWaitSec - 10.0) / 20.f, 0.f, 1.f));

	const USplineComponent* TS = Target->Spline;
	const float Len = YieldMergeStopS;
	const FVector EndP = SplineActor->Spline->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World);
	const float EntryS = TS->GetDistanceAlongSplineAtSplineInputKey(TS->FindInputKeyClosestToWorldLocation(EndP));
	const float MyEtaSec = FMath::Max(0.f, Len - GetCachedDistanceAlongSpline(SplineActor->Spline)) / FMath::Max(400.f, GetForwardSpeedCmps());

	bYieldMergeClear = false;
	TArray<ATrafficCar*> Near;
	Registry->QueryCarsInRadius(EndP, 11000.f, Near);
	for (const ATrafficCar* O : Near)
	{
		const ASplineRoad* L = O && O != this && O->IsPoolActive() ? O->SplineActor : nullptr;
		if (!L || !L->Spline || L == SplineActor || FMath::Abs(O->GetActorLocation().Z - EndP.Z) > 900.0)
		{
			continue;
		}
		const float Bodies = 0.5f * (VehicleLengthCm + O->VehicleLengthCm);
		// Lo que le falta para llegar a mi punto de entrada por los carriles que llevan a el (negativo: ya ha pasado).
		float ToEntry = BIG_NUMBER;
		if (Target->NextRoads.Contains(L))
		{
			ToEntry = EntryS - TS->GetSplineLength() - O->GetCachedDistanceAlongSpline(L->Spline);
		}
		else if (L == Target || (O->LaneChangeState == ELaneChangeState::Changing && O->PendingTargetLane == Target))
		{
			ToEntry = EntryS - TS->GetDistanceAlongSplineAtSplineInputKey(TS->FindInputKeyClosestToWorldLocation(O->GetActorLocation()));
		}
		else
		{
			float D = L->Spline->GetSplineLength() - O->GetCachedDistanceAlongSpline(L->Spline);
			const ASplineRoad* From = L;
			if (L->bIsRoundaboutRing)
			{
				float ExitS = -1.f;
				if (!O->DesiredRoundaboutExitRoad || !O->GetRoundaboutDistanceToDesiredExit(D, ExitS)) { continue; }
				From = O->DesiredRoundaboutExitRoad;
				if (!From->Spline) { continue; }
				D += From->Spline->GetSplineLength();
				if (From == Target) { ToEntry = D - From->Spline->GetSplineLength() + EntryS; }
			}
			// Hasta tres tramos por delante.
			TArray<TPair<const ASplineRoad*, float>, TInlineAllocator<16>> Open;
			Open.Add({ From, D });
			for (int32 i = 0; i < Open.Num() && i < 12 && ToEntry == BIG_NUMBER; ++i)
			{
				for (const ASplineRoad* N : Open[i].Key->NextRoads)
				{
					if (!N || !N->Spline || N->bIsRoundaboutRing) { continue; }
					if (N == Target) { ToEntry = Open[i].Value + EntryS; break; }
					if (Open[i].Value < 11000.f) { Open.Add({ N, Open[i].Value + N->Spline->GetSplineLength() }); }
				}
			}
		}
		if (ToEntry == BIG_NUMBER)
		{
			// De otro carril, pero fisicamente encima del sitio donde voy a entrar.
			if (FVector::DistSquared2D(O->GetActorLocation(), TS->GetLocationAtDistanceAlongSpline(EntryS, ESplineCoordinateSpace::World)) < FMath::Square(320.0))
			{
				return false;
			}
			continue;
		}
		const float V = FMath::Max(0.f, O->GetForwardSpeedCmps());
		if (ToEntry < 0.f)
		{
			if (-ToEntry < Bodies + 250.f) { return false; }
			continue;
		}
		const float Gap = ToEntry - Bodies;
		if (Gap < 450.f)
		{
			return false;
		}
		// Parado en su cola y con sitio: se le puede entrar delante.
		if (V < 100.f)
		{
			continue;
		}
		// Tiempo para arrancar y coger una velocidad parecida a la suya.
		const float Required = (3.2f + V / 450.f) * Patience;
		if (Gap / V - MyEtaSec < Required)
		{
			return false;
		}
	}
	// Sitio por delante al otro lado: si el destino acaba enseguida, lo mira el seguimiento normal.
	bYieldMergeClear = true;
	return true;
}

bool ATrafficCar::IsMergeClearBehind(const ASplineRoad* TargetLane) const
{
	// Los carriles van a trozos: quien viene por el trozo anterior al destino no sale en su lista de vehiculos.
	const UTrafficVehicleRegistrySubsystem* Registry = GetRegistry();
	if (!Registry || !TargetLane || !TargetLane->Spline)
	{
		return true;
	}
	const float MyS = GetCachedDistanceAlongSpline(TargetLane->Spline);
	for (const ATrafficCar* O : Registry->GetAllCars())
	{
		const ASplineRoad* L = IsValid(O) && O != this && O->IsPoolActive() ? O->SplineActor : nullptr;
		if (!L || !L->Spline || L == SplineActor || L == TargetLane || !L->NextRoads.Contains(TargetLane))
		{
			continue;
		}
		const float Back = MyS + L->Spline->GetSplineLength() - O->GetCachedDistanceAlongSpline(L->Spline) - 0.5f * (VehicleLengthCm + O->VehicleLengthCm);
		const float V = FMath::Max(0.f, O->GetForwardSpeedCmps());
		if (Back < FMath::Max(400.f, 300.f + V * 2.f))
		{
			return false;
		}
	}
	return true;
}

bool ATrafficCar::ShouldYieldAtMerge(ASplineRoad* TargetLane, float& OutTargetS, ATrafficCar*& OutBlockingCar) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ShouldYieldAtMerge);
	OutBlockingCar = nullptr;
	OutTargetS = -1.f;

	if (!SplineActor || !SplineActor->Spline || !TargetLane || !TargetLane->Spline)
		return false;

	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float MyLaneLen = SplineActor->Spline->GetSplineLength();
	const float DistToMerge = FMath::Max(0.f, MyLaneLen - MyS);

	const float MySpeed = FMath::Max(150.f, MoveComp ? GetForwardSpeedCmps() : 0.f);
	const float MyETA = DistToMerge / MySpeed;

	const float TargetLen = TargetLane->Spline->GetSplineLength();
	const float ClosestS = GetCachedDistanceAlongSpline(TargetLane->Spline);

	OutTargetS = FMath::Clamp(ClosestS + 300.f, 100.f, TargetLen);

	const TArray<ATrafficCar*>& AllCars = RegistryCarsOnForcedMergeLanes(this);

	for (AActor* A : AllCars)
	{
		ATrafficCar* Other = Cast<ATrafficCar>(A);
		if (!Other || Other == this || !Other->SplineActor || !Other->MoveComp)
			continue;

		if (!Other->bPoolActive)
			continue;

		if (Other->SplineActor == SplineActor)
			continue;

		if (!Other->SplineActor->bIsForcedMergeLane)
			continue;

		if (Other->SplineActor->MergeTargetLane != TargetLane)
			continue;

		const float OtherS = Other->GetCachedDistanceAlongSpline(Other->SplineActor->Spline);
		const float OtherLen = Other->SplineActor->Spline->GetSplineLength();
		const float OtherDist = FMath::Max(0.f, OtherLen - OtherS);

		if (OtherDist > Other->SplineActor->MergeDecisionStartCm)
			continue;

		if (Other->LaneChangeState == ELaneChangeState::Changing &&
			Other->PendingTargetLane == TargetLane)
		{
			OutBlockingCar = Other;
			return true;
		}

		const float ConflictDist = 250.f;

		if (Other->bMergeReservationGranted && Other->ReservedMergeTargetS >= 0.f)
		{
			if (FMath::Abs(Other->ReservedMergeTargetS - OutTargetS) < ConflictDist)
			{
				OutBlockingCar = Other;
				return true;
			}
		}

		if (Other->bOwnsMergeSlot && Other->ReservedMergeTargetS >= 0.f)
		{
			if (FMath::Abs(Other->ReservedMergeTargetS - OutTargetS) < ConflictDist)
			{
				OutBlockingCar = Other;
				return true;
			}
		}

		const float OtherSpeed = FMath::Max(150.f, Other->GetForwardSpeedCmps());
		const float OtherETA = OtherDist / OtherSpeed;

		const bool bOtherWins =
			(OtherETA + MergePriorityBiasSec < MyETA) ||
			(FMath::IsNearlyEqual(OtherETA, MyETA, 0.15f) && OtherDist < DistToMerge);

		if (bOtherWins)
		{
			OutBlockingCar = Other;
			return true;
		}
	}

	return false;
}

bool ATrafficCar::IsLaneAlongside(const ASplineRoad* Lane) const
{
	if (!Lane || !Lane->Spline)
	{
		return false;
	}
	// LeftParallel/RightParallel valen para todo el carril, pero el vecino puede empezar despues o haberse acabado ya:
	// en Eje73D_M2b los coches se pasaban a un carril que empezaba 150 m mas adelante e iban campo a traves.
	const FVector Loc = GetActorLocation();
	const FVector OnLane = Lane->Spline->GetLocationAtDistanceAlongSpline(
		GetCachedDistanceAlongSpline(Lane->Spline), ESplineCoordinateSpace::World);
	return FVector::DistSquared2D(OnLane, Loc) <= FMath::Square(LaneChangeMaxLateralCm)
		&& FMath::Abs(OnLane.Z - Loc.Z) <= 300.f;
}

bool ATrafficCar::IsLaneChangeCandidateAllowed(const ASplineRoad* Candidate) const
{
	if (!Candidate || !SplineActor)
	{
		return false;
	}

	if (!IsLaneAlongside(Candidate))
	{
		return false;
	}

	if (Candidate == SplineActor)
	{
		return false;
	}

	if (Candidate->bIsForcedMergeLane)
	{
		return false;
	}

	// No permitimos cambios laterales hacia/desde carriles de intersección
	// para evitar trayectorias raras y conflictos justo en la zona crítica.
	if (Candidate->bIsIntersectionApproach || Candidate->bIsIntersectionExit)
	{
		return false;
	}

	if (SplineActor->bIsIntersectionApproach || SplineActor->bIsIntersectionExit)
	{
		return false;
	}

	if (Candidate->bIsRoundaboutApproach || Candidate->bIsRoundaboutRing || Candidate->bIsRoundaboutExit)
	{
		return false;
	}

	if (SplineActor->bIsRoundaboutApproach || SplineActor->bIsRoundaboutRing || SplineActor->bIsRoundaboutExit)
	{
		return false;
	}

	return true;
}

bool ATrafficCar::IsNearAnyMergeZone(float DistanceCm) const
{
	if (!SplineActor || !SplineActor->Spline)
		return false;

	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float MyLen = SplineActor->Spline->GetSplineLength();
	const float MyDistToEnd = FMath::Max(0.f, MyLen - MyS);

	if (SplineActor->bIsForcedMergeLane && MyDistToEnd <= DistanceCm)
		return true;

	if (SplineActor->LeftParallel && SplineActor->LeftParallel->bIsForcedMergeLane)
	{
		const ASplineRoad* Other = SplineActor->LeftParallel;
		const float OtherDistThreshold = FMath::Max(Other->MergeDecisionStartCm, DistanceCm);
		if (MyDistToEnd <= OtherDistThreshold)
			return true;
	}

	if (SplineActor->RightParallel && SplineActor->RightParallel->bIsForcedMergeLane)
	{
		const ASplineRoad* Other = SplineActor->RightParallel;
		const float OtherDistThreshold = FMath::Max(Other->MergeDecisionStartCm, DistanceCm);
		if (MyDistToEnd <= OtherDistThreshold)
			return true;
	}

	return false;
}

bool ATrafficCar::ShouldCooperateAtMerge(float& OutSpeedFactor, float& OutExtraHeadwaySec, float& OutBrakeStrength) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ShouldCooperateAtMerge);
	OutSpeedFactor = 1.0f;
	OutExtraHeadwaySec = 0.0f;
	OutBrakeStrength = 0.0f;
	// Con el modelo nuevo colabora quien se lo pide el que entra (ComputeMergeCoopCapCmps).
	if (IsNewMergeModel())
	{
		return false;
	}

	if (!bEnableCooperativeMerge || !SplineActor || !SplineActor->Spline || !SplineActor->VehicleList || !MoveComp)
	{
		return false;
	}

	// Este coche debe estar en el carril receptor, no en el que desaparece.
	ASplineRoad* ForcedMergeNeighbor = nullptr;

	if (SplineActor->LeftParallel &&
		SplineActor->LeftParallel->bIsForcedMergeLane &&
		SplineActor->LeftParallel->MergeTargetLane == SplineActor)
	{
		ForcedMergeNeighbor = SplineActor->LeftParallel;
	}
	else if (SplineActor->RightParallel &&
		SplineActor->RightParallel->bIsForcedMergeLane &&
		SplineActor->RightParallel->MergeTargetLane == SplineActor)
	{
		ForcedMergeNeighbor = SplineActor->RightParallel;
	}

	if (!ForcedMergeNeighbor || !ForcedMergeNeighbor->Spline || !ForcedMergeNeighbor->VehicleList)
	{
		return false;
	}

	// Solo cooperar cerca de la zona de merge
	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float MyLen = SplineActor->Spline->GetSplineLength();
	const float MyDistToEnd = FMath::Max(0.f, MyLen - MyS);

	if (MyDistToEnd > CooperativeMergeLookAheadCm)
	{
		return false;
	}

	// Este coche no debe estar ya ocupado con un cambio de carril propio
	if (LaneChangeState != ELaneChangeState::None)
	{
		return false;
	}

	// Buscar el coche más relevante del carril que desaparece
	const TArray<ATrafficCar*>& AllCars = RegistryCarsOnLane(this, ForcedMergeNeighbor);

	ATrafficCar* Candidate = nullptr;
	float BestOtherDistToEnd = BIG_NUMBER;

	for (AActor* A : AllCars)
	{
		ATrafficCar* Other = Cast<ATrafficCar>(A);
		if (!Other || Other == this)
		{
			continue;
		}

		if (!Other->IsPoolActive() || !Other->SplineActor || !Other->MoveComp)
		{
			continue;
		}

		if (Other->SplineActor != ForcedMergeNeighbor)
		{
			continue;
		}

		if (Other->bMandatoryObstacleAvoidance || Other->bHasObstacleAhead)
		{
			continue;
		}

		// Solo nos interesan coches que realmente estén en fase de merge
		const bool bRelevantState =
			(Other->LaneChangeState == ELaneChangeState::WaitingMerge) ||
			(Other->LaneChangeState == ELaneChangeState::Changing);

		if (!bRelevantState)
		{
			continue;
		}

		const float OtherS = Other->GetCachedDistanceAlongSpline(ForcedMergeNeighbor->Spline);
		const float OtherLen = ForcedMergeNeighbor->Spline->GetSplineLength();
		const float OtherDistToEnd = FMath::Max(0.f, OtherLen - OtherS);

		// Debe estar suficientemente cerca del final como para tener sentido cooperar
		if (OtherDistToEnd > ForcedMergeNeighbor->MergeDecisionStartCm)
		{
			continue;
		}

		// Nos quedamos con el más próximo al merge
		if (OtherDistToEnd < BestOtherDistToEnd)
		{
			BestOtherDistToEnd = OtherDistToEnd;
			Candidate = Other;
		}
	}

	if (!Candidate)
	{
		return false;
	}

	// Estimación del punto donde el coche candidato intentará entrar en este carril receptor

	const float CandidateTargetS =
		Candidate->GetCachedDistanceAlongSpline(SplineActor->Spline);

	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;
	SplineActor->VehicleList->GetNeighborsByDistance(CandidateTargetS, BackA, FrontA);

	// SOLO coopera el coche que queda detrás del punto de inserción
	if (BackA != this)
	{
		return false;
	}

	// Además, este coche debe estar razonablemente cerca del punto objetivo.
	// Así evitamos que cooperen coches demasiado alejados.
	float DistToTarget = CandidateTargetS - MyS;
	if (DistToTarget < 0.f)
	{
		DistToTarget += MyLen;
	}

	if (DistToTarget > 2600.f)
	{
		return false;
	}

	// Si el coche candidato ya está demasiado cerca y este coche va muy lento,
	// tampoco tiene sentido seguir "cooperando" de forma artificial.
	const float MySpeed = FMath::Max(0.f, GetForwardSpeedCmps());
	if (MySpeed < KmhToCmps(15.f))
	{
		return false;
	}

	// Cooperación suave: reducimos un poco velocidad objetivo
	// y aumentamos headway deseado, pero sin bloquear la vía.
	/*eSpeedFactor, DriverCooperationFactor);
	OutExtraHeadwaySec = CooperativeExtraHeadwaySec * DriverCooperationFactor;
	OutBrakeStrength = CooperativeMaxBrakeStrength * DriverCooperationFactor;
	*/
	OutSpeedFactor = CooperativeMergeSpeedFactor;
	OutExtraHeadwaySec = CooperativeExtraHeadwaySec;
	OutBrakeStrength = CooperativeMaxBrakeStrength;
	return true;
}

float ATrafficCar::ComputeLaneChangeBlendAlpha() const
{
    if (LaneChangeState != ELaneChangeState::Changing)
    {
        return 0.f;
    }

    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
    const float Elapsed = Now - LaneChangeStartTime;

    return FMath::Clamp(Elapsed / FMath::Max(0.1f, ActiveLaneChangeDurationSec), 0.f, 1.f);
}

float ATrafficCar::ComputeLaneChangeDurationSec(const ASplineRoad* TargetLane, bool bForcedMerge, bool bObstacle) const
{
	const float BaseSec = FMath::Max(0.1f, bForcedMerge ? ForcedMergeLaneChangeDuration : LaneChangeDuration);
	if (!TargetLane || !TargetLane->Spline)
	{
		return BaseSec;
	}

	// Desplazamiento lateral real hasta el carril destino.
	const FVector Loc = GetActorLocation();
	const FVector OnTarget = TargetLane->Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World);
	const float LateralM = FVector::Dist2D(Loc, OnTarget) / 100.f;
	if (LateralM < 0.05f)
	{
		return BaseSec;
	}

	// Perfil suave tipo seno: a_lat_max = 2*pi*W/T^2  ->  T = sqrt(2*pi*W/a_max)
	const float AccelSec = FMath::Sqrt(2.f * UE_PI * LateralM / FMath::Max(0.5f, LaneChangeMaxLateralAccelMs2));

	// Velocidad lateral pico ~ (pi/2)*W/T, limitada por el angulo maximo respecto al carril.
	float HeadingSec = 0.f;
	if (!bObstacle)
	{
		const float SpeedMs = FMath::Max(1.f, GetForwardSpeedCmps() / 100.f);
		const float TanMax = FMath::Tan(FMath::DegreesToRadians(FMath::Clamp(LaneChangeMaxHeadingDeg, 3.f, 45.f)));
		HeadingSec = (0.5f * UE_PI * LateralM) / (SpeedMs * TanMax);
	}

	// Por obstaculo se prioriza esquivar: solo limite de aceleracion y techo mas corto.
	const float MaxSec = FMath::Max(BaseSec, bObstacle ? FMath::Min(3.f, LaneChangeMaxDurationSec) : LaneChangeMaxDurationSec);
	return FMath::Clamp(FMath::Max3(BaseSec, AccelSec, HeadingSec), BaseSec, MaxSec);
}

bool ATrafficCar::IsTargetLaneSegmentOccupied(
	const ASplineRoad* TargetLane,
	float TargetS,
	float HalfWindowCm) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, IsTargetLaneSegmentOccupied);
	if (!TargetLane || !TargetLane->VehicleList || !TargetLane->Spline || !GetWorld())
	{
		return true;
	}

	const float LaneLen = TargetLane->Spline->GetSplineLength();
	if (LaneLen <= KINDA_SMALL_NUMBER)
	{
		return true;
	}

	const bool bLoopLane = TargetLane->VehicleList->bLoopLane;

	auto ClampS = [&](float S) -> float
	{
		if (bLoopLane)
		{
			while (S < 0.f)
			{
				S += LaneLen;
			}

			while (S >= LaneLen)
			{
				S -= LaneLen;
			}

			return S;
		}

		return FMath::Clamp(S, 0.f, LaneLen);
	};

	auto DistanceAlongLane = [&](float A, float B) -> float
	{
		const float SA = ClampS(A);
		const float SB = ClampS(B);

		const float D = FMath::Abs(SA - SB);

		if (bLoopLane)
		{
			return FMath::Min(D, LaneLen - D);
		}

		return D;
	};

	TargetS = ClampS(TargetS);

	FTrafficCarList AllCars;
	GatherCarsAffectingLane(this, TargetLane, AllCars);

	for (AActor* Actor : AllCars)
	{
		const ATrafficCar* Other = Cast<ATrafficCar>(Actor);
		if (!Other || Other == this || !Other->bPoolActive)
		{
			continue;
		}

		// IMPORTANTE:
		// Antes solo se comprobaban coches cuyo SplineActor ya era TargetLane.
		// Ahora también bloqueamos coches que están cambiando DESDE o HACIA ese carril.
		const bool bOtherAffectsTargetLane =
			Other->SplineActor == TargetLane ||
			Other->PendingTargetLane == TargetLane ||
			Other->PreviousSpline == TargetLane;

		if (!bOtherAffectsTargetLane)
		{
			continue;
		}

		float OtherS = -1.f;
		bool bHasValidS = false;

		// Si el coche ya pertenece oficialmente al carril, intentamos usar VehicleList.
		if (Other->SplineActor == TargetLane)
		{
			bHasValidS = TargetLane->VehicleList->GetDistanceOf(
				const_cast<ATrafficCar*>(Other),
				OtherS
			);
		}

		// Fallback importante:
		// Durante el cambio de carril puede que el coche todavía no esté registrado
		// en el VehicleList del carril destino, pero físicamente ya lo invade.
		if (!bHasValidS)
		{

			OtherS =
				Other->GetCachedDistanceAlongSpline(TargetLane->Spline);

			bHasValidS = true;
		}

		if (!bHasValidS)
		{
			continue;
		}

		OtherS = ClampS(OtherS);

		const bool bOtherIsChanging =
			Other->LaneChangeState == ELaneChangeState::Changing;

		const float OtherHalfLength =
			FMath::Max(150.f, Other->VehicleLengthCm * 0.5f);

		// Si el otro coche está cambiando de carril, ampliamos su zona de ocupación
		// porque realmente está ocupando dos carriles durante unos instantes.
		const float LaneChangeExtraSafetyCm =
			bOtherIsChanging ? FMath::Max(350.f, Other->VehicleLengthCm * 0.75f) : 0.f;

		const float DynamicWindow =
			FMath::Max(0.f, HalfWindowCm) +
			OtherHalfLength +
			LaneChangeExtraSafetyCm;

		const float DistS = DistanceAlongLane(TargetS, OtherS);

		if (DistS < DynamicWindow)
		{
			return true;
		}
	}

	return false;
}

void ATrafficCar::AbortLaneChangeToPreviousLane()
{
	if (!PreviousSpline || !PreviousSpline->Spline || !PreviousSpline->VehicleList)
	{
		return;
	}

	PendingTargetLane = nullptr;
	PendingTargetS = -1.f;

	LaneChangeProgress = 0.f;
	LaneChangeState = ELaneChangeState::Cooldown;
	LaneChangeCooldown = FMath::Max(0.3f, LaneChangeCooldownSec * 0.5f);

	bMergeReservationGranted = false;
	ReservedMergeTargetS = -1.f;
	MergeConflictCar = nullptr;
	bOwnsMergeSlot = false;
	MergeSlotAcquireTime = -BIG_NUMBER;

	PreviousSpline = nullptr;

	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(0.35f);
		MoveComp->SetSteeringInput(0.f);
	}

	if (bDebugObstacleAvoidance)
	{
		UE_LOG(LogTemp, Warning,
			TEXT("[%s] Obstacle appeared on pending lane -> abort lane change"),
			*GetName());
	}
}

bool ATrafficCar::ShouldForceReturnToPreferredLane() const
{
	if (!bEnableReturnToPreferredLane || !SplineActor || !PreferredCruiseLane || !SplineActor->Spline)
	{
		return false;
	}

	if (SplineActor == PreferredCruiseLane)
	{
		return false;
	}

	if (SplineActor->LaneSide != ETrafficLaneSide::LeftMost)
	{
		return false;
	}

	// Este pequeño porcentaje puede permanecer más en el izquierdo.
	if (bAllowLongLeftLaneCruise)
	{
		return false;
	}

	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	const float TimeOnCurrentLane =
		CurrentLaneEnterTime > -BIG_NUMBER * 0.5f
		? Now - CurrentLaneEnterTime
		: 0.f;

	const float CurrentS =
		GetCachedDistanceAlongSpline(SplineActor->Spline);

	const float DistanceOnCurrentLane =
		CurrentLaneEnterS > -BIG_NUMBER * 0.5f
		? FMath::Max(0.f, CurrentS - CurrentLaneEnterS)
		: 0.f;

	const bool bTooMuchTime =
		TimeOnCurrentLane >= FMath::Max(0.f, ForceReturnToPreferredLaneAfterSec);

	const bool bTooMuchDistance =
		DistanceOnCurrentLane >= FMath::Max(0.f, ForceReturnToPreferredLaneAfterDistanceCm);

	return bTooMuchTime || bTooMuchDistance;
}
