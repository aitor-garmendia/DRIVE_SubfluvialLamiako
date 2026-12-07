// ATrafficCar -- Transiciones entre carreteras (fin de spline -> siguiente).
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Objects/TrafficLog.h"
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

bool ATrafficCar::HasUsableNextRoad() const
{
    if (!SplineActor)
    {
        return false;
    }

    for (ASplineRoad* Next : SplineActor->NextRoads)
    {
        if (IsValid(Next) && Next->Spline && Next->VehicleList)
        {
            return true;
        }
    }

    // Una aproximación gestionada por intersección también tiene continuidad real,
    // aunque el flujo lógico se haga a través de la salida deseada.
    if (SplineActor->bIsIntersectionApproach)
    {
        if (IsValid(DesiredExitRoad) && DesiredExitRoad->Spline && DesiredExitRoad->VehicleList)
        {
            return true;
        }

        if (IsValid(PlannedNextRoad) && PlannedNextRoad->Spline && PlannedNextRoad->VehicleList)
        {
            return true;
        }

        if (SplineActor->IntersectionController)
        {
            return true;
        }
    }

	if (SplineActor->bIsRoundaboutApproach)
	{
		if (SplineActor->RoundaboutController)
		{
			return true;
		}
	}

	if (SplineActor->bIsRoundaboutRing)
	{
		if (DesiredRoundaboutExitRoad && DesiredRoundaboutExitRoad->Spline && DesiredRoundaboutExitRoad->VehicleList)
		{
			return true;
		}

		if (SplineActor->RoundaboutController)
		{
			return true;
		}
	}

	if (SplineActor->bIsRoundaboutExit)
	{
		for (ASplineRoad* Next : SplineActor->NextRoads)
		{
			if (IsValid(Next) && Next->Spline && Next->VehicleList)
			{
				return true;
			}
		}

		return false;
	}

    return false;
}

const ASplineRoad* ATrafficCar::ChooseNextRoad() const
{
	if (!SplineActor) return nullptr;

	TArray<ASplineRoad*> ValidNext;
	for (ASplineRoad* Next : SplineActor->NextRoads)
	{
		if (IsValid(Next) && Next->Spline && Next->VehicleList)
		{
			ValidNext.Add(Next);
		}
	}

	if (ValidNext.Num() == 0)
	{
		return nullptr;
	}

	// Plan de glorieta: en un abanico de carriles de acceso, las ramas que llevan a otro carril de la misma glorieta
	// ceden su peso a las que llevan al previsto. Las que no van a la glorieta conservan exactamente su probabilidad
	// (antes se quitaban las otras y estas ganaban proporcion: al Eje32 bajo Artaza iba la mitad en vez de un tercio).
	TArray<uint32> PlanMasks;
	bool bPlanFilter = false;
	const uint32 PlanWant = RbPlanLane >= 0 ? (1u << RbPlanLane) : 0u;
	if (RbPlanCtrl && RbPlanLane >= 0 && ValidNext.Num() > 1)
	{
		for (const ASplineRoad* N : ValidNext)
		{
			PlanMasks.Add(GetRoundaboutPlanReachMask(N));
			bPlanFilter |= (PlanMasks.Last() & PlanWant) != 0;
		}
	}

	if (!bRandomizeNextRoad || ValidNext.Num() == 1)
	{
		if (bPlanFilter)
		{
			for (int32 i = 0; i < ValidNext.Num(); ++i)
			{
				if (PlanMasks[i] & PlanWant)
				{
					return ValidNext[i];
				}
			}
		}
		return ValidNext[0];
	}

	// Proporciones de giro: pesos del carril si los tiene; si no, en un acceso de cruce con opcion de seguir recto,
	// StraightShare recto y el resto entre los giros; si no, a partes iguales.
	TArray<float> Weights;
	Weights.Init(1.f, ValidNext.Num());
	const TArray<float>& Explicit = SplineActor->NextRoadWeights;
	if (Explicit.Num() > 0 && Explicit.Num() == SplineActor->NextRoads.Num())
	{
		for (int32 i = 0; i < ValidNext.Num(); ++i)
		{
			const int32 Idx = SplineActor->NextRoads.IndexOfByKey(ValidNext[i]);
			Weights[i] = Explicit.IsValidIndex(Idx) ? FMath::Max(0.f, Explicit[Idx]) : 0.f;
		}
	}
	else if (SplineActor->bIsIntersectionApproach && SplineActor->IntersectionController)
	{
		const float Share = FMath::Clamp(SplineActor->IntersectionController->StraightShare, 0.f, 1.f);
		TArray<bool> bStraight;
		bStraight.Init(false, ValidNext.Num());
		int32 NumStraight = 0;
		for (int32 i = 0; i < ValidNext.Num(); ++i)
		{
			bStraight[i] = ComputeTurnTypeToRoad(SplineActor, ValidNext[i]) == EIntersectionTurnType::Straight;
			NumStraight += bStraight[i] ? 1 : 0;
		}
		const int32 NumTurn = ValidNext.Num() - NumStraight;
		if (NumStraight > 0 && NumTurn > 0)
		{
			for (int32 i = 0; i < ValidNext.Num(); ++i)
			{
				Weights[i] = bStraight[i] ? Share / NumStraight : (1.f - Share) / NumTurn;
			}
		}
	}

	if (bPlanFilter)
	{
		float RbMass = 0.f, GoodMass = 0.f;
		for (int32 i = 0; i < ValidNext.Num(); ++i)
		{
			RbMass += PlanMasks[i] ? Weights[i] : 0.f;
			GoodMass += (PlanMasks[i] & PlanWant) ? Weights[i] : 0.f;
		}
		for (int32 i = 0; i < ValidNext.Num(); ++i)
		{
			if (PlanMasks[i])
			{
				Weights[i] = (PlanMasks[i] & PlanWant)
					? (GoodMass > KINDA_SMALL_NUMBER ? Weights[i] * RbMass / GoodMass : RbMass)
					: 0.f;
			}
		}
	}

	float Sum = 0.f;
	for (const float W : Weights)
	{
		Sum += W;
	}
	if (Sum <= KINDA_SMALL_NUMBER)
	{
		return ValidNext[FMath::RandRange(0, ValidNext.Num() - 1)];
	}
	float R = FMath::FRand() * Sum;
	for (int32 i = 0; i < ValidNext.Num(); ++i)
	{
		R -= Weights[i];
		if (R <= 0.f)
		{
			return ValidNext[i];
		}
	}
	return ValidNext.Last();
}

void ATrafficCar::CommitRoadTransition(ASplineRoad* TargetRoad, float EntryS)
{
	if (!TargetRoad || !TargetRoad->Spline || !TargetRoad->VehicleList)
	{
		return;
	}

	if (!SplineActor || !SplineActor->VehicleList)
	{
		return;
	}

	USplineComponent* OldSpline = SplineActor->Spline;
	USplineComponent* NewSpline = TargetRoad->Spline;

	if (!OldSpline || !NewSpline)
	{
		return;
	}

	const bool bDirectManagedIntersectionTransition =
		SplineActor &&
		SplineActor->bIsIntersectionApproach &&
		TargetRoad &&
		TargetRoad->bIsIntersectionExit;

	// 1) Quitamos el coche de la spline actual
	SplineActor->VehicleList->UnregisterVehicle(this);
	bRegisteredInVehicleList = false;

	// 2) Cambiamos referencia lógica a la nueva carretera,
	//    PERO sin mover físicamente el coche
	SplineActor = TargetRoad;
	PreferredCruiseLane = FindRightMostLaneFrom(TargetRoad);

	// 3) Calculamos el punto de entrada real sobre la nueva spline
	//    usando la posición actual del coche, para evitar teleport.
	float SafeEntryS = GetCachedDistanceAlongSpline(NewSpline);

	CurrentLaneEnterTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	CurrentLaneEnterS = SafeEntryS;

	const float LaneLen = NewSpline->GetSplineLength();

	// Seguridad extra: limitar la entrada a una zona razonable al principio de la spline
	// para no “enganchar” puntos raros si la spline está cerca en otro tramo.
	const float MaxEntryWindowCm = FMath::Max(NextRoadTransitionTriggerCm + 250.f, 600.f);
	SafeEntryS = FMath::Clamp(SafeEntryS, 0.f, FMath::Min(MaxEntryWindowCm, LaneLen));

	// 4) Si hay coche delante en la nueva spline, recolocamos SOLO el S lógico
	//    para respetar hueco, pero sin mover físicamente el actor
	AActor* BackA = nullptr;
	AActor* FrontA = nullptr;
	TargetRoad->VehicleList->GetNeighborsByDistance(SafeEntryS, BackA, FrontA);

	if (FrontA)
	{
		ATrafficCar* FrontCar = Cast<ATrafficCar>(FrontA);
		if (FrontCar)
		{
			float FrontRearS = 0.f;
			float FrontFrontS = 0.f;

			if (TargetRoad->VehicleList->GetVehicleBounds(FrontCar, FrontRearS, FrontFrontS))
			{
				const float DesiredGap = FMath::Max(MinGapCm, VehicleLengthCm * 1.2f);

				SafeEntryS = FrontRearS - DesiredGap - VehicleLengthCm * 0.5f;

				while (SafeEntryS < 0.f)
				{
					SafeEntryS += LaneLen;
				}
			}
		}
	}

	// 5) Registrar inmediatamente en la nueva VehicleList
	const float SpeedMs = GetForwardSpeedMs();
	const float HalfLengthCm = VehicleLengthCm * 0.5f;

	SplineActor->VehicleList->RegisterVehicle(this, SafeEntryS, SpeedMs, HalfLengthCm, TrailerRearExtraCm);
	bRegisteredInVehicleList = true;

	// 6) Forzamos orden inmediato y reacquirimos líder
	SplineActor->VehicleList->UpdateAndSort();
	VehicleLeader = Cast<ATrafficCar>(SplineActor->VehicleList->GetLeader(this));
	ForcedPostTransitionLeader = VehicleLeader;
	ForcedPostTransitionLeaderUntil = GetWorld() ? (GetWorld()->GetTimeSeconds() + PostTransitionLeaderHoldSec) : -BIG_NUMBER;

	// 7) Pequeña amortiguación tras transición: sin teleport, pero sí reducimos empuje
	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), 0.25f));
		MoveComp->SetSteeringInput(0.f);
	}

	bRoadTransitionInProgress = false;
	PendingNextRoad = nullptr;
	PlannedNextRoad = nullptr;
	ReleaseIntersectionReservation();

	if (bDirectManagedIntersectionTransition)
	{
		IntersectionDriveState = EIntersectionDriveState::Crossing;
	}
	else if (!SplineActor->bIsIntersectionApproach && !SplineActor->bIsIntersectionExit)
	{
		PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
		DesiredExitRoad = nullptr;
		bIntersectionRouteLocked = false;
	}

	LastRoadTransitionTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -BIG_NUMBER;

	PostTransitionSafetyUntil =
		GetWorld()
		? GetWorld()->GetTimeSeconds() + PostTransitionSafetyHoldSec
		: -BIG_NUMBER;

	LaneChangeState = ELaneChangeState::None;
	MergeConflictCar = nullptr;
	bMergeReservationGranted = false;
	ReservedMergeTargetS = -1.f;
	bOwnsMergeSlot = false;
	MergeSlotAcquireTime = -BIG_NUMBER;

	bInRoadTransitionGrace = true;
	RoadTransitionGraceStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	if (!SplineActor->bIsIntersectionApproach && !SplineActor->bIsIntersectionExit && !bHasActiveIntersectionOccupancy)
	{
		IntersectionDriveState = EIntersectionDriveState::None;
	}

	if (bDebugNextRoadTransition)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("[%s] Road transition (NO TELEPORT) -> %s | EntryS=%.1f SafeEntryS=%.1f | Leader=%s"),
			*GetName(),
			*GetNameSafe(TargetRoad),
			EntryS,
			SafeEntryS,
			*GetNameSafe(VehicleLeader));
	}
}

bool ATrafficCar::TryTransitionToNextRoad()
{
	if (!bEnableNextRoadTransition) return false;
	if (!SplineActor || !SplineActor->Spline || !SplineActor->VehicleList) return false;

	const float CurrentLength = SplineActor->Spline->GetSplineLength();
	const float CurrentS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float DistToEnd = FMath::Max(0.f, CurrentLength - CurrentS);

	if (DistToEnd > NextRoadTransitionTriggerCm)
	{
		return false;
	}

	// El carril se acaba a mitad de un cambio: si ya esta mas en el carril nuevo que en el viejo, se da por hecho y sigue
	// por el nuevo (antes volvia siempre a la continuacion del viejo).
	if (LaneChangeState == ELaneChangeState::Changing && PendingTargetLane && PendingTargetLane->VehicleList &&
		!SplineActor->bIsForcedMergeLane && LaneChangeProgress >= 0.6f)
	{
		FinalizeLaneChange();
		return false;
	}

	ASplineRoad* TargetRoad = nullptr;
	if (PlannedNextRoad && PlannedNextRoad->Spline && PlannedNextRoad->VehicleList)
	{
		TargetRoad = PlannedNextRoad;
	}
	else
	{
		const ASplineRoad* Chosen = ChooseNextRoad();
		if (!Chosen)
		{
			return false;
		}

		TargetRoad = const_cast<ASplineRoad*>(Chosen);
	}

	if (!TargetRoad->Spline || !TargetRoad->VehicleList)
	{
		return false;
	}

	bRoadTransitionInProgress = true;
	PendingNextRoad = TargetRoad;

	const float BaseEntryS = 50.f;
	const float EntryS = BaseEntryS + FMath::Clamp(NextRoadTransitionTriggerCm - DistToEnd, 0.f, 200.f);

	CommitRoadTransition(TargetRoad, EntryS);
	return true;
}

bool ATrafficCar::CommitRoadTransitionExplicitS(ASplineRoad* TargetRoad, float EntryS)
{
	if (!TargetRoad || !TargetRoad->Spline || !TargetRoad->VehicleList)
	{
		return false;
	}

	if (!SplineActor || !SplineActor->VehicleList)
	{
		return false;
	}

	USplineComponent* NewSpline = TargetRoad->Spline;
	const float LaneLen = NewSpline->GetSplineLength();

	if (LaneLen <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	auto NormalizeS = [LaneLen](float S)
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
	};

	const bool bLoop = TargetRoad->VehicleList->bLoopLane;

	float SafeEntryS = bLoop
		? NormalizeS(EntryS)
		: FMath::Clamp(EntryS, 0.f, LaneLen);

	ATrafficCar* TransitionFrontLeader = nullptr;
	float TransitionFrontGapCm = BIG_NUMBER;

	if (!CanCommitTransitionToRoad(TargetRoad, SafeEntryS, TransitionFrontLeader, TransitionFrontGapCm))
	{
		if (MoveComp)
		{
			MoveComp->SetThrottleInput(0.f);
			MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), TransitionBlockedBrakeStrength));
		}

		PostTransitionSafetyUntil =
			GetWorld()
			? GetWorld()->GetTimeSeconds() + 0.35f
			: -BIG_NUMBER;

		if (bDebugNextRoadTransition)
		{
			UE_LOG(LogTrafficCar, Log,
				TEXT("[%s] Explicit road transition BLOCKED -> %s | EntryS=%.1f | Front=%s | Gap=%.1f"),
				*GetName(),
				*GetNameSafe(TargetRoad),
				SafeEntryS,
				*GetNameSafe(TransitionFrontLeader),
				TransitionFrontGapCm);
		}

		return false;
	}

	SplineActor->VehicleList->UnregisterVehicle(this);
	bRegisteredInVehicleList = false;

	SplineActor = TargetRoad;

	PreferredCruiseLane = FindRightMostLaneFrom(TargetRoad);

	const float SpeedMs = GetForwardSpeedMs();
	const float HalfLengthCm = VehicleLengthCm * 0.5f;
	CurrentLaneEnterTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	CurrentLaneEnterS = SafeEntryS;
	SplineActor->VehicleList->RegisterVehicle(this, SafeEntryS, SpeedMs, HalfLengthCm, TrailerRearExtraCm);
	bRegisteredInVehicleList = true;

	SplineActor->VehicleList->UpdateAndSort();

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	SplineActor->VehicleList->GetNeighborsByDistance(SafeEntryS, Pred, Succ);

	VehicleLeader = TransitionFrontLeader;

	if (!VehicleLeader)
	{
		VehicleLeader = Cast<ATrafficCar>(Succ);
	}

	if (!VehicleLeader)
	{
		VehicleLeader = Cast<ATrafficCar>(SplineActor->VehicleList->GetLeader(this));
	}

	ForcedPostTransitionLeader = VehicleLeader;
	ForcedPostTransitionLeaderUntil =
		GetWorld()
		? GetWorld()->GetTimeSeconds() + PostTransitionLeaderHoldSec
		: -BIG_NUMBER;

	PostTransitionSafetyUntil =
		GetWorld()
		? GetWorld()->GetTimeSeconds() + PostTransitionSafetyHoldSec
		: -BIG_NUMBER;

	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(FMath::Max(MoveComp->GetBrakeInput(), 0.45f));
		MoveComp->SetSteeringInput(0.f);
	}

	bRoadTransitionInProgress = false;
	PendingNextRoad = nullptr;
	PlannedNextRoad = nullptr;

	LastRoadTransitionTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -BIG_NUMBER;

	LaneChangeState = ELaneChangeState::None;
	MergeConflictCar = nullptr;
	bMergeReservationGranted = false;
	ReservedMergeTargetS = -1.f;
	bOwnsMergeSlot = false;
	MergeSlotAcquireTime = -BIG_NUMBER;

	bInRoadTransitionGrace = true;
	RoadTransitionGraceStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	if (bDebugNextRoadTransition)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("[%s] Explicit road transition -> %s | EntryS=%.1f | Leader=%s"),
			*GetName(),
			*GetNameSafe(TargetRoad),
			SafeEntryS,
			*GetNameSafe(VehicleLeader));
	}

	return true;
}

/*bool ATrafficCar::CanCommitTransitionToRoad(
	ASplineRoad* TargetRoad,
	float TargetS,
	ATrafficCar*& OutFrontCar,
	float& OutFrontGapCm) const
{
	OutFrontCar = nullptr;
	OutFrontGapCm = BIG_NUMBER;

	if (!TargetRoad || !TargetRoad->Spline || !TargetRoad->VehicleList)
	{
		return false;
	}

	const float LaneLen = TargetRoad->Spline->GetSplineLength();
	if (LaneLen <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	auto NormalizeS = [LaneLen](float S)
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
	};

	const bool bLoop = TargetRoad->VehicleList->bLoopLane;

	const float QueryS = bLoop
		? NormalizeS(TargetS)
		: FMath::Clamp(TargetS, 0.f, LaneLen);

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;

	TargetRoad->VehicleList->GetNeighborsByDistance(QueryS, Pred, Succ);

	ATrafficCar* FrontCar = Cast<ATrafficCar>(Succ);
	if (!FrontCar)
	{
		return true;
	}

	float FrontRearS = 0.f;
	float FrontFrontS = 0.f;

	if (!TargetRoad->VehicleList->GetVehicleBounds(FrontCar, FrontRearS, FrontFrontS))
	{
		return true;
	}

	const float MyFrontS = QueryS + VehicleLengthCm * 0.5f;

	float Gap = FrontRearS - MyFrontS;

	if (Gap < 0.f)
	{
		if (bLoop)
		{
			Gap += LaneLen;
		}
		else
		{
			// En carril abierto, si el gap sale negativo,
			// el supuesto "front car" no está realmente delante de forma usable.
			return false;
		}
	}

	OutFrontCar = FrontCar;
	OutFrontGapCm = Gap;

	const float RequiredGap = FMath::Max(
		TransitionMinFrontGapCm,
		MinGapCm + FMath::Max(0.f, MoveComp ? GetForwardSpeedCmps() : 0.f) * 0.45f
	);

	return Gap >= RequiredGap;
}*/

bool ATrafficCar::CanCommitTransitionToRoad(ASplineRoad* TargetRoad, float TargetS, ATrafficCar*& OutFrontCar, float& OutFrontGapCm) const
{
	OutFrontCar = nullptr;
	OutFrontGapCm = BIG_NUMBER;

	if (!TargetRoad || !TargetRoad->Spline || !TargetRoad->VehicleList)
	{
		return false;
	}

	const float LaneLen = TargetRoad->Spline->GetSplineLength();
	if (LaneLen <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	auto NormalizeS = [LaneLen](float S)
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
	};

	auto ForwardDelta = [LaneLen](float FromS, float ToS)
	{
		float D = ToS - FromS;
		if (D < 0.f)
		{
			D += LaneLen;
		}
		return D;
	};

	const bool bLoop = TargetRoad->VehicleList->bLoopLane;
	const bool bTargetIsRoundaboutRing = TargetRoad->bIsRoundaboutRing;
	const bool bTargetIsRoundaboutExit = TargetRoad->bIsRoundaboutExit;

	// Entrada al anillo con permiso del controlador: el permiso ya ha comprobado el hueco. Exigir aqui otro hueco
	// distinto dejaba al coche parado en la boca invadiendo el anillo (el de detras frena por el) y, con varias
	// entradas a la vez, la glorieta se cerraba sobre si misma. Solo se rechaza si hay contacto fisico; el
	// espaciado lo regulan el seguimiento y el sensor frontal.
	const bool bPermittedRingEntry = bTargetIsRoundaboutRing && ActiveRoundaboutController && ActiveRoundaboutController->HasEnterPermission(this);
	const float RequiredFrontGap = bPermittedRingEntry ? 50.f : (bTargetIsRoundaboutRing ? RoundaboutEntryCommitFrontGapCm : (bTargetIsRoundaboutExit ? RoundaboutExitCommitFrontGapCm : TransitionMinFrontGapCm));
	const float RequiredBackGap = bPermittedRingEntry ? 0.f : (bTargetIsRoundaboutRing ? RoundaboutEntryCommitBackGapCm : (bTargetIsRoundaboutExit ? RoundaboutExitCommitBackGapCm : 0.f));
	const float QueryS = bLoop ? NormalizeS(TargetS) : FMath::Clamp(TargetS, 0.f, LaneLen);

	const float HalfLen = VehicleLengthCm * 0.5f;
	const float MyRearS = bLoop ? NormalizeS(QueryS - HalfLen) : QueryS - HalfLen;
	const float MyFrontS = bLoop ? NormalizeS(QueryS + HalfLen) : QueryS + HalfLen;

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	TargetRoad->VehicleList->GetNeighborsByDistance(QueryS, Pred, Succ);

	ATrafficCar* FrontCar = Cast<ATrafficCar>(Succ);
	ATrafficCar* BackCar = Cast<ATrafficCar>(Pred);

	// ---------- Comprobación frontal ----------
	if (FrontCar)
	{
		float FrontRearS = 0.f;
		float FrontFrontS = 0.f;

		if (TargetRoad->VehicleList->GetVehicleBounds(FrontCar, FrontRearS, FrontFrontS))
		{
			if (bLoop)
			{
				FrontRearS = NormalizeS(FrontRearS);
			}

			const float FrontGap =
				bLoop
				? ForwardDelta(MyFrontS, FrontRearS)
				: FrontRearS - MyFrontS;

			OutFrontCar = FrontCar;
			OutFrontGapCm = FrontGap;

			// Paso entre carriles del anillo, en marcha y en paralelo: con el de delante a mi velocidad o mas rapido basta
			// 3 m (el seguimiento abre la distancia). Con los 6,5 m de entrar desde un acceso, ~25 coches por prueba de 13
			// min perdian el traspaso con el hueco ya aceptado, 10-13 rechazos seguidos (2026-12-07).
			const float ReqFront = bRbxRingTransferCommit && bTargetIsRoundaboutRing &&
				FrontCar->GetForwardSpeedCmps() >= GetForwardSpeedCmps() - 100.f ? FMath::Min(RequiredFrontGap, 300.f) : RequiredFrontGap;
			if (FrontGap < ReqFront)
			{
				return false;
			}
		}
	}

	// ---------- Comprobación trasera / ocupación del punto de entrada ----------
	// Si el coche de detras esta parado precisamente por mi (su sensor frontal me ve en la boca de la glorieta
	// o en la incorporacion), esperar a que deje hueco es un bloqueo mutuo: hay que pasar.
	const bool bBackWaitsForMe = BackCar && BackCar->SensorBlocker.Get() == this && BackCar->GetForwardSpeedMs() < 1.5f;
	if (BackCar && !bBackWaitsForMe)
	{
		float BackRearS = 0.f;
		float BackFrontS = 0.f;

		if (TargetRoad->VehicleList->GetVehicleBounds(BackCar, BackRearS, BackFrontS))
		{
			if (bLoop)
			{
				BackFrontS = NormalizeS(BackFrontS);
			}

			const float BackGap =
				bLoop
				? ForwardDelta(BackFrontS, MyRearS)
				: MyRearS - BackFrontS;

			if (BackGap < RequiredBackGap)
			{
				return false;
			}
		}
	}

	return true;
}
