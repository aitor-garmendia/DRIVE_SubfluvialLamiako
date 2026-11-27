// ATrafficCar -- Rotondas: entrada, circulacion y salida.
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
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

void ATrafficCar::UpdateRoundaboutControllerBinding()
{
	if (!SplineActor)
	{
		ActiveRoundaboutController = nullptr;
		return;
	}

	ActiveRoundaboutController = SplineActor->RoundaboutController;
}

void ATrafficCar::UpdatePlannedRoundaboutExit()
{
	if (!SplineActor || !ActiveRoundaboutController)
	{
		DesiredRoundaboutExitRoad = nullptr;
		return;
	}

	if (DesiredRoundaboutExitRoad && DesiredRoundaboutExitRoad->Spline && DesiredRoundaboutExitRoad->VehicleList)
	{
		return;
	}

	TArray<ASplineRoad*> ValidExits;

	// Carril interior de una glorieta de varios carriles: salidas del exterior, sin la primera tras la entrada (para
	// esa se entra por el carril derecho, segun la DGT).
	const ATrafficRoundaboutController* ExitCtrl = ActiveRoundaboutController;
	if (ActiveRoundaboutController->Exits.Num() == 0 && ActiveRoundaboutController->OuterRing)
	{
		ExitCtrl = ActiveRoundaboutController->OuterRing;
	}
	for (const FRoundaboutExit& Exit : ExitCtrl->Exits)
	{
		if (Exit.ExitLane && Exit.ExitLane->Spline && Exit.ExitLane->VehicleList)
		{
			ValidExits.Add(Exit.ExitLane);
		}
	}
	if (ExitCtrl != ActiveRoundaboutController)
	{
		if (ValidExits.Num() == 0)
		{
			DesiredRoundaboutExitRoad = nullptr;
			return;
		}
		if (ValidExits.Num() > 2 && ExitCtrl->RingLane && ExitCtrl->RingLane->Spline)
		{
			const USplineComponent* OS = ExitCtrl->RingLane->Spline;
			const float OLen = OS->GetSplineLength();
			const FVector EntryP = SplineActor->Spline->GetLocationAtSplinePoint(SplineActor->Spline->GetNumberOfSplinePoints() - 1, ESplineCoordinateSpace::World);
			const float EntryS = OS->GetDistanceAlongSplineAtSplineInputKey(OS->FindInputKeyClosestToWorldLocation(EntryP));
			int32 First = INDEX_NONE;
			float Best = BIG_NUMBER;
			for (int32 i = 0; i < ValidExits.Num(); ++i)
			{
				const float ExS = ExitCtrl->GetExitSForExitLane(ValidExits[i]);
				const float D = ExS < 0.f ? BIG_NUMBER : FMath::Fmod(ExS - EntryS + 2.f * OLen, OLen);
				if (D < Best)
				{
					Best = D;
					First = i;
				}
			}
			if (First != INDEX_NONE)
			{
				ValidExits.RemoveAt(First);
			}
		}
		DesiredRoundaboutExitRoad = ValidExits[FMath::RandRange(0, ValidExits.Num() - 1)];
		return;
	}

	if (ValidExits.Num() == 0)
	{
		DesiredRoundaboutExitRoad = nullptr;
		return;
	}

	// Cambio de sentido: la salida del mismo ramal es la que queda justo antes de la entrada en el sentido del anillo.
	// Se elige con UTurnShare; el resto, a partes iguales entre las demas salidas.
	int32 UTurnIdx = INDEX_NONE;
	const ASplineRoad* Ring = ActiveRoundaboutController->RingLane;
	if (SplineActor->bIsRoundaboutApproach && Ring && Ring->Spline && ValidExits.Num() > 1)
	{
		const float RingLen = Ring->Spline->GetSplineLength();
		const float EntryS = ActiveRoundaboutController->GetEntrySForApproach(SplineActor);
		float Best = BIG_NUMBER;
		for (int32 i = 0; EntryS >= 0.f && RingLen > KINDA_SMALL_NUMBER && i < ValidExits.Num(); ++i)
		{
			const float ExitS = ActiveRoundaboutController->GetExitSForExitLane(ValidExits[i]);
			if (ExitS < 0.f)
			{
				continue;
			}
			float D = FMath::Fmod(EntryS - ExitS, RingLen);
			if (D < 0.f)
			{
				D += RingLen;
			}
			if (D < Best)
			{
				Best = D;
				UTurnIdx = i;
			}
		}
	}

	if (UTurnIdx != INDEX_NONE)
	{
		if (FMath::FRand() < FMath::Clamp(ActiveRoundaboutController->UTurnShare, 0.f, 1.f))
		{
			DesiredRoundaboutExitRoad = ValidExits[UTurnIdx];
			return;
		}
		ValidExits.RemoveAt(UTurnIdx);
	}

	const int32 Index = FMath::RandRange(0, ValidExits.Num() - 1);
	DesiredRoundaboutExitRoad = ValidExits[Index];
}

void ATrafficCar::UpdateRoundaboutState()
{
	if (!SplineActor || !SplineActor->Spline)
	{
		RoundaboutDriveState = ERoundaboutDriveState::None;
		DesiredRoundaboutExitRoad = nullptr;
		return;
	}

	if (SplineActor->bIsRoundaboutApproach)
	{
		if (!ActiveRoundaboutController)
		{
			RoundaboutDriveState = ERoundaboutDriveState::Approaching;
			return;
		}

		const float DistToEnd = GetDistanceToIntersection();

		if (DistToEnd <= SplineActor->RoundaboutDecisionStartCm)
		{
			UpdatePlannedRoundaboutExit();

			if (DesiredRoundaboutExitRoad)
			{
				ActiveRoundaboutController->RegisterApproachingVehicle(
					this,
					SplineActor,
					DesiredRoundaboutExitRoad);

				RoundaboutDriveState =
					ActiveRoundaboutController->HasEnterPermission(this)
					? ERoundaboutDriveState::Entering
					: ERoundaboutDriveState::WaitingGap;
			}
		}
		else
		{
			RoundaboutDriveState = ERoundaboutDriveState::Approaching;
		}

		return;
	}

	if (SplineActor->bIsRoundaboutRing)
	{
		bool bStillEntering = false;

		if (RoundaboutEntryStartSOnRing >= 0.f && SplineActor->Spline && GetWorld())
		{
			const float Now = GetWorld()->GetTimeSeconds();
			const float Elapsed = Now - RoundaboutEntryStartTime;

			const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
			const float Len = SplineActor->Spline->GetSplineLength();

			float TravelledFromEntry = MyS - RoundaboutEntryStartSOnRing;
			if (TravelledFromEntry < 0.f)
			{
				TravelledFromEntry += Len;
			}

			bStillEntering = Elapsed <= RoundaboutEnterHoldSec || TravelledFromEntry <= RoundaboutEnterBlendDistanceCm;
		}

		RoundaboutDriveState = bStillEntering ? ERoundaboutDriveState::Entering : ERoundaboutDriveState::Circulating;
		return;
	}

	if (SplineActor->bIsRoundaboutExit)
	{
		RoundaboutDriveState = ERoundaboutDriveState::Leaving;
		return;
	}

	RoundaboutDriveState = ERoundaboutDriveState::None;
	DesiredRoundaboutExitRoad = nullptr;
}

/*float ATrafficCar::ComputeRoundaboutTargetSpeed_Cmps() const
{
	if (!SplineActor)
	{
		return BIG_NUMBER;
	}

	if (SplineActor->bIsRoundaboutApproach)
	{
		if (ActiveRoundaboutController && ActiveRoundaboutController->ShouldVehicleStop(this))
		{
			const float DistToEnd = GetDistanceToIntersection();
			const float StopLineDist =
				DistToEnd - FMath::Max(0.f, SplineActor->RoundaboutStopLineDistanceCm) - VehicleLengthCm * 0.5f;

			if (StopLineDist <= SplineActor->RoundaboutDecisionStartCm)
			{
				const float BrakeDecel = FMath::Max(80.f, ComfortableDecelCmps2);
				return FMath::Sqrt(2.f * BrakeDecel * FMath::Max(0.f, StopLineDist));
			}
		}

		return KmhToCmps(RoundaboutApproachSpeedKmh);
	}

	if (SplineActor->bIsRoundaboutRing)
	{
		float DistToExit = BIG_NUMBER;
		float ExitS = -1.f;

		if (GetRoundaboutDistanceToDesiredExit(DistToExit, ExitS) &&
			DistToExit <= RoundaboutExitQueueStartCm)
		{
			float ExitGap = BIG_NUMBER;
			const bool bExitBlocked = IsDesiredRoundaboutExitBlocked(ExitGap);

			if (bExitBlocked)
			{
				const float StopDistance =
					FMath::Max(0.f, DistToExit - RoundaboutExitStopBeforeCm);

				if (StopDistance <= 35.f)
				{
					return 0.f;
				}

				const float BrakeDecel = FMath::Max(120.f, ComfortableDecelCmps2);
				const float AllowedSpeed =
					FMath::Sqrt(2.f * BrakeDecel * StopDistance);

				return FMath::Min(
					KmhToCmps(RoundaboutCirculationSpeedKmh),
					AllowedSpeed
				);
			}
		}

		return KmhToCmps(RoundaboutCirculationSpeedKmh);
	}

	if (SplineActor->bIsRoundaboutExit)
	{
		return KmhToCmps(SpeedLimitKmh);
	}

	return BIG_NUMBER;
}*/

float ATrafficCar::ComputeRoundaboutTargetSpeed_Cmps() const
{
	if (!SplineActor)
	{
		return BIG_NUMBER;
	}

	if (SplineActor->bIsRoundaboutApproach)
	{
		const bool bHasPermission =
			ActiveRoundaboutController &&
			ActiveRoundaboutController->HasEnterPermission(this);

		// Entrada geometrica: como mucho RoundaboutEntryMaxSpeedKmh en la linea, frenando desde antes, tenga o no
		// permiso (antes, con permiso temprano, entraba a la velocidad de la via: ~0,7 g en el anillo).
		const float FrontToLineCm =
			GetDistanceToIntersection() - FMath::Max(0.f, SplineActor->RoundaboutStopLineDistanceCm) - VehicleLengthCm * 0.5f;
		const float EntryCmps = KmhToCmps(RoundaboutEntryMaxSpeedKmh);
		const float EntryProfileCmps = FMath::Sqrt(
			EntryCmps * EntryCmps + 2.f * FMath::Max(80.f, ComfortableDecelCmps2) * FMath::Max(0.f, FrontToLineCm));

		// Si ya tengo permiso, no sigo "creeping" a velocidad de aproximación.
		// Entro con una velocidad controlada pero decidida.
		if (bHasPermission)
		{
			return EntryProfileCmps;
		}

		if (ActiveRoundaboutController && ActiveRoundaboutController->ShouldVehicleStop(this))
		{
			const float DistToEnd = GetDistanceToIntersection();
			const float StopLineDist =
				DistToEnd - FMath::Max(0.f, SplineActor->RoundaboutStopLineDistanceCm) - VehicleLengthCm * 0.5f;

			if (StopLineDist <= SplineActor->RoundaboutDecisionStartCm)
			{
				const float BrakeDecel = FMath::Max(80.f, ComfortableDecelCmps2);
				const float StopSpeedCmps =
					FMath::Sqrt(2.f * BrakeDecel * FMath::Max(0.f, StopLineDist));

				return FMath::Min(StopSpeedCmps, EntryProfileCmps);
			}
		}

		// RoundaboutApproachSpeedKmh (8 km/h por defecto) ya no se aplica a todo el acceso: los coches se
		// arrastraban 140 m. La aproximacion la marca el perfil de entrada.
		return EntryProfileCmps;
	}

	if (SplineActor->bIsRoundaboutRing)
	{
		// Como minimo la velocidad de entrada (RoundaboutCirculationSpeedKmh vale 14 por defecto: colas en los
		// accesos); el limite por curvatura del anillo actua aparte.
		const float CirculationCmps = KmhToCmps(FMath::Max(RoundaboutCirculationSpeedKmh, RoundaboutEntryMaxSpeedKmh));
		const float EnterCmps = KmhToCmps(RoundaboutEnterSpeedKmh);

		if (RoundaboutEntryStartSOnRing >= 0.f &&
			SplineActor->Spline &&
			GetWorld())
		{
			const float Now = GetWorld()->GetTimeSeconds();
			const float Elapsed = Now - RoundaboutEntryStartTime;

			const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
			const float Len = SplineActor->Spline->GetSplineLength();

			float TravelledFromEntry = MyS - RoundaboutEntryStartSOnRing;
			if (TravelledFromEntry < 0.f)
			{
				TravelledFromEntry += Len;
			}

			const bool bStillEntering =
				Elapsed <= RoundaboutEnterHoldSec ||
				TravelledFromEntry <= RoundaboutEnterBlendDistanceCm;

			if (bStillEntering)
			{
				return KmhToCmps(RoundaboutEntryMaxSpeedKmh);
			}
		}

		float DistToExit = BIG_NUMBER;
		float ExitS = -1.f;

		if (GetRoundaboutDistanceToDesiredExit(DistToExit, ExitS) &&
			DistToExit <= RoundaboutExitQueueStartCm)
		{
			float ExitGap = BIG_NUMBER;
			const bool bExitBlocked = IsDesiredRoundaboutExitBlocked(ExitGap);

			if (bExitBlocked)
			{
				const float SlowFactor = FMath::Clamp(RoundaboutBlockedExitSpeedFactor, 0.35f, 1.0f);
				return FMath::Max(KmhToCmps(3.f), CirculationCmps * SlowFactor);
			}
		}

		return CirculationCmps;
	}

	if (SplineActor->bIsRoundaboutExit)
	{
		return KmhToCmps(SpeedLimitKmh);
	}

	return BIG_NUMBER;
}

bool ATrafficCar::ShouldStopForRoundabout() const
{
	if (!ActiveRoundaboutController || !SplineActor)
	{
		return false;
	}

	if (!SplineActor->bIsRoundaboutApproach)
	{
		return false;
	}

	return ActiveRoundaboutController->ShouldVehicleStop(this);
}

bool ATrafficCar::TryRoundaboutRingTransfer()
{
	ATrafficRoundaboutController* Outer = ActiveRoundaboutController ? ActiveRoundaboutController->OuterRing : nullptr;
	if (!Outer || !Outer->RingLane || !Outer->RingLane->Spline || !DesiredRoundaboutExitRoad || !GetWorld() ||
		LaneChangeState != ELaneChangeState::None)
	{
		return false;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (Now - RingTransferLastTrySec < 0.25f)
	{
		return false;
	}
	USplineComponent* OS = Outer->RingLane->Spline;
	const float OLen = OS->GetSplineLength();
	const float ExitS = Outer->GetExitSForExitLane(DesiredRoundaboutExitRoad);
	if (ExitS < 0.f || OLen < 100.f)
	{
		return false;
	}
	const float MyOS = OS->GetDistanceAlongSplineAtSplineInputKey(OS->FindInputKeyClosestToWorldLocation(GetActorLocation()));
	const float DistToExit = FMath::Fmod(ExitS - MyOS + 2.f * OLen, OLen);
	const float V = FMath::Max(300.f, GetForwardSpeedCmps());
	// Ventana: entre ~1,2 s y ~3,5 s antes de la salida (y no mas de media vuelta).
	const float WinMin = FMath::Max(600.f, 1.2f * V);
	const float WinMax = FMath::Min(0.5f * OLen, FMath::Max(2500.f, 3.5f * V));
	if (DistToExit < WinMin || DistToExit > WinMax)
	{
		return false;
	}
	RingTransferLastTrySec = Now;
	const float TargetS = FMath::Fmod(MyOS + FMath::Max(400.f, 0.6f * V), OLen);
	const FVector TargetP = OS->GetLocationAtDistanceAlongSpline(TargetS, ESplineCoordinateSpace::World);
	// Cede al carril exterior como si entrase en el (hueco critico reducido: ya va en marcha y en paralelo).
	const float RequiredSec = 0.6f * Outer->EntryCriticalGapSec * FMath::Clamp(GetDriverGapFactor(), 0.7f, 1.4f);
	if (!Outer->AcceptsGapAt(this, TargetP, 0.f, RequiredSec))
	{
		return false;
	}
	ATrafficRoundaboutController* Inner = ActiveRoundaboutController;
	if (!CommitRoadTransitionExplicitS(Outer->RingLane, TargetS))
	{
		return false;
	}
	Inner->NotifyVehicleExitedRing(this);
	ActiveRoundaboutController = Outer;
	RoundaboutEntryStartSOnRing = TargetS;
	RoundaboutEntryStartTime = Now;
	return true;
}

bool ATrafficCar::GetRoundaboutDistanceToDesiredExit(
	float& OutDistToExitCm,
	float& OutExitS) const
{
	OutDistToExitCm = BIG_NUMBER;
	OutExitS = -1.f;

	if (!SplineActor ||
		!SplineActor->bIsRoundaboutRing ||
		!SplineActor->Spline ||
		!ActiveRoundaboutController ||
		!DesiredRoundaboutExitRoad)
	{
		return false;
	}

	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float ExitS = ActiveRoundaboutController->GetExitSForExitLane(DesiredRoundaboutExitRoad);

	if (ExitS < 0.f)
	{
		return false;
	}

	const float Len = SplineActor->Spline->GetSplineLength();

	float DistToExit = ExitS - MyS;
	if (DistToExit < 0.f)
	{
		DistToExit += Len;
	}

	OutDistToExitCm = DistToExit;
	OutExitS = ExitS;
	return true;
}

bool ATrafficCar::IsDesiredRoundaboutExitBlocked(float& OutGapCm) const
{
	OutGapCm = BIG_NUMBER;

	if (!DesiredRoundaboutExitRoad ||
		!DesiredRoundaboutExitRoad->Spline ||
		!DesiredRoundaboutExitRoad->VehicleList)
	{
		return true;
	}

	ATrafficCar* FrontCar = nullptr;
	float FrontGapCm = BIG_NUMBER;

	const bool bCanCommit =
		CanCommitTransitionToRoad(
			DesiredRoundaboutExitRoad,
			50.f,
			FrontCar,
			FrontGapCm);

	OutGapCm = FrontGapCm;
	return !bCanCommit;
}
