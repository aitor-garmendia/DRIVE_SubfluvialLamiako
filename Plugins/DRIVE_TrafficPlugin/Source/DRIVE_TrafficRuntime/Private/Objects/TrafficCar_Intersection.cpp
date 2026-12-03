// ATrafficCar -- Intersecciones: prioridad, reservas, conflictos de trayectoria.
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

bool ATrafficCar::IsApproachingIntersection() const
{
    if (!bEnableIntersectionYield || !SplineActor || !SplineActor->Spline)
    {
        return false;
    }

    if (!SplineActor->bIsIntersectionApproach)
    {
        return false;
    }

    const float DistToEnd = GetDistanceToIntersection();
    return DistToEnd <= SplineActor->IntersectionDecisionStartCm;
}

void ATrafficCar::UpdatePlannedIntersectionRoute()
{
    if (!SplineActor || !SplineActor->bIsIntersectionApproach)
    {
        PlannedNextRoad = nullptr;
        DesiredExitRoad = nullptr;
        PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
        bIntersectionRouteLocked = false;
        return;
    }

    if (!bIntersectionRouteLocked || !DesiredExitRoad || !DesiredExitRoad->Spline || !DesiredExitRoad->VehicleList)
    {
        const ASplineRoad* Chosen = ChooseNextRoad();
        DesiredExitRoad = const_cast<ASplineRoad*>(Chosen);
        bIntersectionRouteLocked = (DesiredExitRoad != nullptr);
    }

    PlannedNextRoad = DesiredExitRoad;

	if (bDebugIntersectionLogic)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("[%s] Intersection route chosen | Entry=%s | Exit=%s"),
			*GetName(),
			*GetNameSafe(SplineActor),
			*GetNameSafe(DesiredExitRoad));
	}

    if (PlannedNextRoad)
    {
        PlannedIntersectionTurn = ComputeTurnTypeToRoad(SplineActor, PlannedNextRoad);
    }
    else
    {
        PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
    }
}

EIntersectionTurnType ATrafficCar::ComputeTurnTypeToRoad(const ASplineRoad* FromRoad, const ASplineRoad* ToRoad) const
{
    if (!FromRoad || !ToRoad || !FromRoad->Spline || !ToRoad->Spline)
    {
        return EIntersectionTurnType::Unknown;
    }

    const float FromLen = FromRoad->Spline->GetSplineLength();

    const FVector FromDir =
        FromRoad->Spline->GetDirectionAtDistanceAlongSpline(
            FMath::Max(0.f, FromLen - 100.f),
            ESplineCoordinateSpace::World).GetSafeNormal();

    const FVector ToDir =
        ToRoad->Spline->GetDirectionAtDistanceAlongSpline(
            100.f,
            ESplineCoordinateSpace::World).GetSafeNormal();

    const float Dot = FVector::DotProduct(FromDir, ToDir);
    const float CrossZ = FVector::CrossProduct(FromDir, ToDir).Z;

    if (Dot > 0.75f)
    {
        return EIntersectionTurnType::Straight;
    }

    // UE es de mano izquierda (+X adelante, +Y derecha, +Z arriba): girar hacia +Y (derecha)
    // da CrossZ > 0. Antes estaba al reves y los giros (e intermitentes) salian en espejo.
    if (CrossZ > 0.f)
    {
        return EIntersectionTurnType::Right;
    }

    return EIntersectionTurnType::Left;
}

float ATrafficCar::GetDistanceToIntersection() const
{
    if (!SplineActor || !SplineActor->Spline)
    {
        return BIG_NUMBER;
    }

    const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);
    const float Len = SplineActor->Spline->GetSplineLength();
    return FMath::Max(0.f, Len - S);
}

float ATrafficCar::GetETAtoIntersection() const
{
    const float DistCm = GetDistanceToIntersection();
    const float SpeedCmps = FMath::Max(120.f, MoveComp ? GetForwardSpeedCmps() : 0.f);
    return DistCm / SpeedCmps;
}

void ATrafficCar::GatherIntersectionCandidates(TArray<ATrafficCar*>& OutCars) const
{
    OutCars.Reset();

    if (!GetWorld() || !SplineActor || !SplineActor->bIsIntersectionApproach)
    {
        return;
    }

    const TArray<ATrafficCar*>& AllCars = RegistryCarsOnIntersectionApproaches(this);

    for (AActor* A : AllCars)
    {
        ATrafficCar* Other = Cast<ATrafficCar>(A);
        if (!Other || Other == this)
        {
            continue;
        }

        if (!Other->IsPoolActive())
        {
            continue;
        }

        if (!Other->SplineActor || !Other->SplineActor->Spline)
        {
            continue;
        }

        if (!Other->SplineActor->bIsIntersectionApproach)
        {
            continue;
        }

        if (!Other->IsApproachingIntersection())
        {
            continue;
        }

        OutCars.Add(Other);
    }
}

bool ATrafficCar::IsOtherOnMyRightAtIntersection(const ATrafficCar* Other) const
{
    if (!Other || !SplineActor || !SplineActor->Spline || !Other->SplineActor || !Other->SplineActor->Spline)
    {
        return false;
    }

    const float MyLen = SplineActor->Spline->GetSplineLength();
    const float OtherLen = Other->SplineActor->Spline->GetSplineLength();

    const FVector MyDir =
        SplineActor->Spline->GetDirectionAtDistanceAlongSpline(
            FMath::Max(0.f, MyLen - 100.f),
            ESplineCoordinateSpace::World).GetSafeNormal();

    const FVector OtherDir =
        Other->SplineActor->Spline->GetDirectionAtDistanceAlongSpline(
            FMath::Max(0.f, OtherLen - 100.f),
            ESplineCoordinateSpace::World).GetSafeNormal();

    // Derecha real en UE (mano izquierda): Up x Dir. El otro viene por mi derecha si circula
    // hacia mi izquierda (-MyRight). Antes Dir x Up daba la izquierda: se cedia a la izquierda.
    const FVector MyRight = FVector::CrossProduct(FVector::UpVector, MyDir).GetSafeNormal();

    return FVector::DotProduct(OtherDir, -MyRight) > 0.7f;
}

bool ATrafficCar::IsOppositeApproach(const ATrafficCar* Other) const
{
    if (!Other || !SplineActor || !SplineActor->Spline || !Other->SplineActor || !Other->SplineActor->Spline)
    {
        return false;
    }

    const float MyLen = SplineActor->Spline->GetSplineLength();
    const float OtherLen = Other->SplineActor->Spline->GetSplineLength();

    const FVector MyDir =
        SplineActor->Spline->GetDirectionAtDistanceAlongSpline(
            FMath::Max(0.f, MyLen - 100.f),
            ESplineCoordinateSpace::World).GetSafeNormal();

    const FVector OtherDir =
        Other->SplineActor->Spline->GetDirectionAtDistanceAlongSpline(
            FMath::Max(0.f, OtherLen - 100.f),
            ESplineCoordinateSpace::World).GetSafeNormal();

    return FVector::DotProduct(MyDir, OtherDir) < -0.7f;
}

bool ATrafficCar::PathsConflictAtIntersection(const ATrafficCar* Other) const
{
    if (!Other || Other == this)
    {
        return false;
    }

    if (!SplineActor || !Other->SplineActor)
    {
        return false;
    }

    if (Other->SplineActor == SplineActor)
    {
        return false;
    }

    return DoPlannedPathsConflict(Other);
}

bool ATrafficCar::HasPriorityOver(const ATrafficCar* Other) const
{
    if (!Other)
    {
        return true;
    }

    if (!PathsConflictAtIntersection(Other))
    {
        return true;
    }

    // Si el otro está a mi derecha, yo NO tengo prioridad
    if (IsOtherOnMyRightAtIntersection(Other))
    {
        return false;
    }

    // Si yo giro a la izquierda frente a un opuesto que va recto o derecha, cedo
    if (PlannedIntersectionTurn == EIntersectionTurnType::Left &&
        IsOppositeApproach(Other) &&
        (Other->PlannedIntersectionTurn == EIntersectionTurnType::Straight ||
         Other->PlannedIntersectionTurn == EIntersectionTurnType::Right))
    {
        return false;
    }

    return true;
}

bool ATrafficCar::ShouldYieldAtIntersection() const
{
    if (!IsApproachingIntersection())
    {
        return false;
    }

    if (!PlannedNextRoad)
    {
        return true;
    }

    float EntryGapCm = BIG_NUMBER;
    if (IsTargetRoadEntryBlocked(PlannedNextRoad, EntryGapCm))
    {
        return true;
    }

    TArray<ATrafficCar*> Others;
    GatherIntersectionCandidates(Others);

    const float MyETA = GetETAtoIntersection();
    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

    for (ATrafficCar* Other : Others)
    {
        if (!Other || Other == this)
        {
            continue;
        }

        if (!Other->PlannedNextRoad)
        {
            continue;
        }

        if (!PathsConflictAtIntersection(Other))
        {
            continue;
        }

        const bool bOtherReservationActive =
            Other->bOwnsIntersectionReservation &&
            ((Now - Other->IntersectionReservationAcquireTime) <= Other->IntersectionReservationHoldSec);

        if (bOtherReservationActive)
        {
            return true;
        }

        const float OtherETA = Other->GetETAtoIntersection();

        const bool bOtherWinsByPriority =
            !HasPriorityOver(Other) &&
            (OtherETA <= MyETA + IntersectionYieldBiasSec);

        if (bOtherWinsByPriority)
        {
            return true;
        }

        const bool bArrivesAlmostSameTime =
            FMath::Abs(OtherETA - MyETA) < 0.20f;

        if (bArrivesAlmostSameTime && IsOtherOnMyRightAtIntersection(Other))
        {
            return true;
        }

		if (IsOtherInsideIntersectionConflictZone(Other) && PathsConflictAtIntersection(Other))
		{
			return true;
		}
    }

    return false;
}

void ATrafficCar::BuildPlannedIntersectionPathSamples(TArray<FVector>& OutPoints) const
{
    OutPoints.Reset();

    // Normalmente: del carril actual (acceso) al planificado. Con el giro en curso el coche ya esta en el carril de
    // salida: el recorrido sigue siendo del acceso por el que entro a ese carril.
    const ASplineRoad* FromRoad = SplineActor;
    const ASplineRoad* ToRoad = PlannedNextRoad;
    EIntersectionTurnType Turn = PlannedIntersectionTurn;
    if (IsIntersectionTurnActive())
    {
        FromRoad = IntersectionTurnFromLane.Get();
        ToRoad = SplineActor;
        Turn = ComputeTurnTypeToRoad(FromRoad, ToRoad);
    }
    if (!FromRoad || !FromRoad->Spline || !ToRoad || !ToRoad->Spline)
    {
        return;
    }

    const USplineComponent* Curr = FromRoad->Spline;
    const USplineComponent* Next = ToRoad->Spline;

    const float CurrLen = Curr->GetSplineLength();
    const float NextLen = Next->GetSplineLength();

    const float MyS = GetCachedDistanceAlongSpline(Curr);

    const float EntryStartS = FMath::Max(0.f, CurrLen - IntersectionEntrySampleBackCm);
    const float EntryFromS = FMath::Max(MyS, EntryStartS);
    const float EntryToS = CurrLen;

    const float ExitToS = FMath::Clamp(IntersectionExitSampleForwardCm, 150.f, NextLen);
    const float Step = FMath::Max(30.f, IntersectionPathSampleStepCm);

    // 1) tramo final del carril de entrada
    for (float S = EntryFromS; S <= EntryToS; S += Step)
    {
        OutPoints.Add(Curr->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World));
    }

    const FVector EntryEnd = Curr->GetLocationAtDistanceAlongSpline(CurrLen, ESplineCoordinateSpace::World);
    const FVector ExitStart = Next->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);

    const FVector EntryDir =
        Curr->GetDirectionAtDistanceAlongSpline(FMath::Max(0.f, CurrLen - 100.f), ESplineCoordinateSpace::World).GetSafeNormal();

    const FVector ExitDir =
        Next->GetDirectionAtDistanceAlongSpline(FMath::Min(100.f, NextLen), ESplineCoordinateSpace::World).GetSafeNormal();

    FVector ControlPoint = (EntryEnd + ExitStart) * 0.5f;

    if (Turn == EIntersectionTurnType::Right)
    {
        ControlPoint =
            EntryEnd +
            EntryDir * 120.f +
            ExitDir * IntersectionRightTurnApexBiasCm;
    }
    else if (Turn == EIntersectionTurnType::Left)
    {
        ControlPoint =
            EntryEnd +
            EntryDir * IntersectionLeftTurnApexBiasCm +
            ExitDir * 180.f;
    }
    else
    {
        ControlPoint =
            (EntryEnd + ExitStart) * 0.5f +
            (EntryDir + ExitDir).GetSafeNormal() * 120.f;
    }

    // Giros: punto de control en el cruce de las tangentes de entrada y salida, igual que la geometria con la que el
    // controlador decide los conflictos. Con el sesgo fijo de arriba el giro a la izquierda empezaba antes de tiempo y
    // cruzaba en diagonal por delante (a ~1,5 m) del coche parado en el ceda de la via a la que giraba.
    if (Turn == EIntersectionTurnType::Left || Turn == EIntersectionTurnType::Right)
    {
        const FVector D0 = EntryDir.GetSafeNormal2D();
        const FVector D2 = ExitDir.GetSafeNormal2D();
        const float Den = D0.X * D2.Y - D0.Y * D2.X;
        if (FMath::Abs(Den) > 0.05f)
        {
            const FVector W = ExitStart - EntryEnd;
            const float T = (W.X * D2.Y - W.Y * D2.X) / Den;
            if (T > 0.f)
            {
                ControlPoint = EntryEnd + D0 * T;
                ControlPoint.Z = 0.5f * (EntryEnd.Z + ExitStart.Z);
            }
        }
    }

    // 2) tramo interior: el recorrido explicito de la ruta si lo hay (red importada), si no curva cuadratica simple
    TArray<FVector> Explicit;
    if (FromRoad->IntersectionController && FromRoad->IntersectionController->GetRoutePath(FromRoad, ToRoad, Explicit))
    {
        for (int32 i = 1; i + 1 < Explicit.Num(); ++i)
        {
            OutPoints.Add(Explicit[i]);
        }
    }
    const int32 InternalSamples = Explicit.Num() >= 2 ? 0 : 10;
    for (int32 i = 1; i <= InternalSamples; ++i)
    {
        const float T = (float)i / (float)(InternalSamples + 1);

        const FVector A = FMath::Lerp(EntryEnd, ControlPoint, T);
        const FVector B = FMath::Lerp(ControlPoint, ExitStart, T);
        const FVector P = FMath::Lerp(A, B, T);

        OutPoints.Add(P);
    }

    // 3) tramo inicial del carril de salida
    for (float S = 0.f; S <= ExitToS; S += Step)
    {
        OutPoints.Add(Next->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World));
    }
}

bool ATrafficCar::DoPlannedPathsConflict(const ATrafficCar* Other) const
{
    if (!Other || Other == this)
    {
        return false;
    }

    if (!PlannedNextRoad || !Other->PlannedNextRoad)
    {
        return true;
    }

    TArray<FVector> MyPts;
    TArray<FVector> OtherPts;
    BuildPlannedIntersectionPathSamples(MyPts);
    Other->BuildPlannedIntersectionPathSamples(OtherPts);

    if (MyPts.Num() == 0 || OtherPts.Num() == 0)
    {
        return true;
    }

    const float ThresholdSq = FMath::Square(IntersectionPathConflictDistanceCm);

    for (const FVector& A : MyPts)
    {
        for (const FVector& B : OtherPts)
        {
            if (FVector::DistSquared2D(A, B) <= ThresholdSq)
            {
                return true;
            }
        }
    }

    return false;
}

bool ATrafficCar::IsTargetRoadEntryBlocked(const ASplineRoad* TargetRoad, float& OutGapCm) const
{
    OutGapCm = BIG_NUMBER;

    if (!TargetRoad || !TargetRoad->Spline || !TargetRoad->VehicleList)
    {
        return true;
    }

    AActor* Pred = nullptr;
    AActor* Succ = nullptr;
    TargetRoad->VehicleList->GetNeighborsByDistance(0.f, Pred, Succ);

    const ATrafficCar* FrontCar = Cast<ATrafficCar>(Succ);
    if (!FrontCar)
    {
        return false;
    }

    float FrontRearS = 0.f;
    float FrontFrontS = 0.f;
    if (!TargetRoad->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(FrontCar), FrontRearS, FrontFrontS))
    {
        return false;
    }

    OutGapCm = FrontRearS;
    return OutGapCm < IntersectionEntryBlockDistanceCm;
}

bool ATrafficCar::TryAcquireIntersectionReservation()
{
    if (bOwnsIntersectionReservation)
    {
        return true;
    }

    if (!IsApproachingIntersection() || !PlannedNextRoad)
    {
        return false;
    }

    const float DistToIntersection = GetDistanceToIntersection();
    if (DistToIntersection > IntersectionReservationAcquireCm)
    {
        return false;
    }

    TArray<ATrafficCar*> Others;
    GatherIntersectionCandidates(Others);

    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

    for (ATrafficCar* Other : Others)
    {
        if (!Other || Other == this)
        {
            continue;
        }

        if (!Other->bOwnsIntersectionReservation)
        {
            continue;
        }

        const float Age = Now - Other->IntersectionReservationAcquireTime;
        if (Age > Other->IntersectionReservationHoldSec)
        {
            continue;
        }

        if (PathsConflictAtIntersection(Other))
        {
            return false;
        }
    }

    bOwnsIntersectionReservation = true;
    IntersectionReservationAcquireTime = Now;
    return true;
}

void ATrafficCar::ReleaseIntersectionReservation()
{
    bOwnsIntersectionReservation = false;
    IntersectionReservationAcquireTime = -BIG_NUMBER;
}

float ATrafficCar::ComputeIntersectionAwareSafeSpeed_Cmps() const
{
    float SafeCurrent = ComputeSafeSpeed_Cmps(SplineActor);

    if (!IsApproachingIntersection() || !PlannedNextRoad)
    {
        return SafeCurrent;
    }

    const float SafeNext = ComputeSafeSpeed_Cmps(PlannedNextRoad);
    return FMath::Min(SafeCurrent, SafeNext * 0.92f);
}

bool ATrafficCar::IsOtherInsideIntersectionConflictZone(const ATrafficCar* Other) const
{
    if (!Other || !Other->SplineActor || !Other->SplineActor->Spline)
    {
        return false;
    }

    const float OtherDist = Other->GetDistanceToIntersection();
    return OtherDist <= FMath::Max(Other->SplineActor->IntersectionConflictZoneCm, 250.f);
}

void ATrafficCar::UpdateIntersectionControllerBinding()
{
	if (!SplineActor)
	{
		ActiveIntersectionController = nullptr;
		return;
	}

	ActiveIntersectionController = SplineActor->IntersectionController;
}

void ATrafficCar::UpdateIntersectionState()
{
    if (!SplineActor || !SplineActor->Spline)
    {
        if (!bHasActiveIntersectionOccupancy)
        {
            IntersectionDriveState = EIntersectionDriveState::None;
            DesiredExitRoad = nullptr;
            PlannedNextRoad = nullptr;
            PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
            bIntersectionRouteLocked = false;
        }
        return;
    }

    if (SplineActor->bIsIntersectionExit)
    {
        if (bHasActiveIntersectionOccupancy)
        {
            IntersectionDriveState = EIntersectionDriveState::Leaving;
        }
        return;
    }

    if (!ActiveIntersectionController)
    {
        if (!bHasActiveIntersectionOccupancy && !SplineActor->bIsIntersectionApproach)
        {
            IntersectionDriveState = EIntersectionDriveState::None;
            DesiredExitRoad = nullptr;
            PlannedNextRoad = nullptr;
            PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
            bIntersectionRouteLocked = false;
        }
        return;
    }

    if (SplineActor->bIsIntersectionApproach)
    {
        const float DistToEnd = GetDistanceToIntersection();

        float RequestStartCm = SplineActor->IntersectionDecisionStartCm;
        RequestStartCm = FMath::Max(RequestStartCm, IntersectionYieldApproachStartCm);
        RequestStartCm = FMath::Max(
            RequestStartCm,
            ActiveIntersectionController->StopLineDistanceCm +
            4.0f * FMath::Max(350.f, ActiveIntersectionController->QueueSlotSpacingCm) +
            400.f);

        if (DistToEnd <= RequestStartCm)
        {
            UpdatePlannedIntersectionRoute();
            PlannedNextRoad = DesiredExitRoad;

            if (DesiredExitRoad)
            {
                ActiveIntersectionController->RegisterApproachingVehicle(this, SplineActor, DesiredExitRoad);

                if (bDebugIntersectionLogic)
                {
                    UE_LOG(LogTrafficCar, Log,
                        TEXT("[%s] Intersection request | Entry=%s | Exit=%s | Granted=%d"),
                        *GetName(),
                        *GetNameSafe(SplineActor),
                        *GetNameSafe(DesiredExitRoad),
                        (int32)ActiveIntersectionController->HasEnterPermission(this));
                }

                IntersectionDriveState = ActiveIntersectionController->HasEnterPermission(this)
                    ? EIntersectionDriveState::Entering
                    : EIntersectionDriveState::WaitingPermission;
            }
            else
            {
                IntersectionDriveState = EIntersectionDriveState::Approaching;
            }
        }
        else
        {
            IntersectionDriveState = EIntersectionDriveState::Approaching;
        }

        return;
    }

    if (!bHasActiveIntersectionOccupancy)
    {
        IntersectionDriveState = EIntersectionDriveState::None;
        DesiredExitRoad = nullptr;
        PlannedNextRoad = nullptr;
        PlannedIntersectionTurn = EIntersectionTurnType::Unknown;
        bIntersectionRouteLocked = false;
    }
}

float ATrafficCar::GetIntersectionTurnSpeedCmps(const ASplineRoad* ExitRoad) const
{
    if (!ActiveIntersectionController || !SplineActor || !ExitRoad)
    {
        return BIG_NUMBER;
    }
    const EIntersectionTurnType Turn = ComputeTurnTypeToRoad(SplineActor, ExitRoad);
    if (Turn != EIntersectionTurnType::Left && Turn != EIntersectionTurnType::Right)
    {
        return BIG_NUMBER;
    }
    const float RadiusCm = ActiveIntersectionController->GetRouteMinRadiusCm(SplineActor, ExitRoad);
    if (RadiusCm >= 1.0e6f)
    {
        return BIG_NUMBER;
    }
    const float V = FMath::Sqrt(FMath::Max(50.f, IntersectionTurnLateralAccelCmps2 * GetDriverCurveLatFactor()) * RadiusCm);
    return FMath::Clamp(V, KmhToCmps(8.f), KmhToCmps(30.f));
}

float ATrafficCar::ComputeIntersectionTurnSpeed_Cmps() const
{
    if (!SplineActor || !SplineActor->Spline)
    {
        return BIG_NUMBER;
    }

    // En el acceso: frenada comoda hacia la velocidad de giro, tenga o no permiso.
    if (SplineActor->bIsIntersectionApproach && ActiveIntersectionController && DesiredExitRoad)
    {
        const float VTurn = GetIntersectionTurnSpeedCmps(DesiredExitRoad);
        if (VTurn >= 1.0e6f)
        {
            return BIG_NUMBER;
        }
        const float FrontToEndCm = FMath::Max(0.f, GetDistanceToIntersection() - VehicleLengthCm * 0.5f);
        return FMath::Sqrt(VTurn * VTurn + 2.f * FMath::Max(100.f, ComfortableDecelCmps2) * FrontToEndCm);
    }

    // Ya en el carril de salida con el giro a medias: tope hasta quedar alineado con el carril (< 12 grados).
    if (IntersectionTurnCapCmps < 1.0e6f && IntersectionTurnLane.Get() == SplineActor)
    {
        const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);
        const FVector LaneDir = SplineActor->Spline->GetDirectionAtDistanceAlongSpline(S, ESplineCoordinateSpace::World).GetSafeNormal2D();
        const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
        if (FVector::DotProduct(LaneDir, Fwd) < FMath::Cos(FMath::DegreesToRadians(12.f)))
        {
            return IntersectionTurnCapCmps;
        }
    }
    return BIG_NUMBER;
}

float ATrafficCar::ComputeManagedIntersectionTargetSpeed_Cmps() const
{
    if (!ActiveIntersectionController || !SplineActor || !SplineActor->Spline)
    {
        return BIG_NUMBER;
    }

    if (!SplineActor->bIsIntersectionApproach)
    {
        return BIG_NUMBER;
    }

    const float SlotSpacing = FMath::Max(350.f, ActiveIntersectionController->QueueSlotSpacingCm);

    float ManagedStartCm = IntersectionYieldApproachStartCm;
    if (ActiveIntersectionController->IsSignedPriorityMode() && SplineActor->ApproachRule != ETrafficApproachRule::Priority)
    {
        ManagedStartCm = FMath::Max(ManagedStartCm, SplineActor->IntersectionDecisionStartCm);
    }
    ManagedStartCm = FMath::Max(
        ManagedStartCm,
        ActiveIntersectionController->StopLineDistanceCm + 4.0f * SlotSpacing + 400.f);

    const float DistToIntersection = GetDistanceToIntersection();
    if (DistToIntersection > ManagedStartCm)
    {
        return BIG_NUMBER;
    }

    const float StopLineCm = FMath::Max(0.f, ActiveIntersectionController->StopLineDistanceCm);
    // Desde el morro (la S del carril es la del centro del coche): antes paraba media longitud pasada la linea.
    const float DistToStopLine = FMath::Max(0.f, DistToIntersection - StopLineCm - VehicleLengthCm * 0.5f);

    const bool bHasPermission = ActiveIntersectionController->HasEnterPermission(this);
    const bool bIsQueued = ActiveIntersectionController->IsVehicleQueued(this);
    const bool bIsHeadVehicle = ActiveIntersectionController->IsHeadVehicle(this);

    const float ManagedApproachCmps = KmhToCmps(IntersectionYieldApproachSpeedKmh);
    const float ManagedEnterCmps = KmhToCmps(IntersectionEnterSpeedKmh);
    const float CreepCmps = KmhToCmps(FMath::Max(2.f, IntersectionCreepSpeedKmh));
    const float QueueFollowCmps = KmhToCmps(FMath::Max(
        IntersectionYieldApproachSpeedKmh + 1.5f,
        IntersectionCreepSpeedKmh + 2.0f));

    const float StopTolCm = FMath::Max(10.f, IntersectionHardStopToleranceCm);
    const float StopDecel = FMath::Max(80.f, ComfortableDecelCmps2);

    const float HeadCreepBandCm =
        FMath::Max(260.f, ActiveIntersectionController->GrantStopLineToleranceCm + 80.f);

    const float QueueCreepBandCm =
        FMath::Max(120.f, ActiveIntersectionController->QueueBumperGapCm + 60.f);

    if (bHasPermission)
    {
        // Cruce senalizado: el que sigue recto no reduce; los giros a velocidad de giro.
        if (ActiveIntersectionController->IsSignedPriorityMode())
        {
            if (PlannedIntersectionTurn == EIntersectionTurnType::Straight)
            {
                return BIG_NUMBER;
            }
            return KmhToCmps(FMath::Max(IntersectionEnterSpeedKmh, 18.f));
        }
        return ManagedEnterCmps;
    }

    if (!bIsQueued)
    {
        return BIG_NUMBER;
    }

    float DistToQueueTargetCm = BIG_NUMBER;
    const bool bHasQueueTarget =
        ActiveIntersectionController->GetDistanceToQueueTargetCm(this, DistToQueueTargetCm);

    if (!bHasQueueTarget)
    {
        return BIG_NUMBER;
    }

    // ===== COCHE CABEZA =====
    // Cruce senalizado, acceso con ceda/stop: frenada natural hacia la linea (sin arrastrarse a
    // velocidad de cola). Si hay hueco el controlador concede el paso ya despacio y entra sin parar.
    if (bIsHeadVehicle && ActiveIntersectionController->IsSignedPriorityMode() &&
        SplineActor->ApproachRule != ETrafficApproachRule::Priority)
    {
        if (DistToStopLine <= StopTolCm)
        {
            return 0.f;
        }
        return FMath::Sqrt(2.f * StopDecel * FMath::Max(0.f, DistToStopLine - StopTolCm));
    }

    if (bIsHeadVehicle)
    {
        if (DistToStopLine <= StopTolCm)
        {
            return 0.f;
        }

        const float StopCap = FMath::Sqrt(2.f * StopDecel * FMath::Max(0.f, DistToStopLine));
        const float BaseCap = FMath::Min(ManagedApproachCmps, StopCap);

        if (DistToStopLine <= HeadCreepBandCm)
        {
            return FMath::Max(CreepCmps, BaseCap);
        }

        return BaseCap;
    }

    // ===== RESTO DE LA COLA =====
    if (DistToQueueTargetCm <= FMath::Max(StopTolCm, ActiveIntersectionController->QueueTargetToleranceCm))
    {
        return 0.f;
    }

    const float StopCap = FMath::Sqrt(2.f * StopDecel * FMath::Max(0.f, DistToQueueTargetCm));
    const float BaseCap = FMath::Min(QueueFollowCmps, StopCap);

    if (DistToQueueTargetCm <= QueueCreepBandCm)
    {
        return FMath::Max(CreepCmps, BaseCap);
    }

    return BaseCap;
}

bool ATrafficCar::ShouldStopForManagedIntersection() const
{
    if (!ActiveIntersectionController || !SplineActor || !SplineActor->bIsIntersectionApproach)
    {
        return false;
    }

    if (!IsApproachingIntersection())
    {
        return false;
    }

    // Defensa adicional: solo el cabeza puede entrar en hard stop.
    if (!ActiveIntersectionController->IsHeadVehicle(this))
    {
        return false;
    }

    return ActiveIntersectionController->ShouldVehicleStop(this);
}

bool ATrafficCar::IsInIntersectionProtectionZone() const
{
	if (!SplineActor || !SplineActor->Spline)
	{
		return false;
	}

	if (SplineActor->bIsIntersectionApproach)
	{
		return GetDistanceToIntersection() <= 2200.f;
	}

	if (SplineActor->bIsIntersectionExit)
	{
		const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);
		return S <= 1200.f;
	}

	if (IntersectionDriveState == EIntersectionDriveState::Entering ||
		IntersectionDriveState == EIntersectionDriveState::Crossing ||
		IntersectionDriveState == EIntersectionDriveState::Leaving)
	{
		return true;
	}

	return false;
}

void ATrafficCar::OnDetectionBoxBeginOverlap(
	UPrimitiveComponent* OverlappedComp,
	AActor* OtherActor,
	UPrimitiveComponent* OtherComp,
	int32 OtherBodyIndex,
	bool bFromSweep,
	const FHitResult& SweepResult
)
{
	// Stub vacío para mantener compatibilidad con la UFUNCTION declarada en el header.
}

void ATrafficCar::OnDetectionBoxEndOverlap(
	UPrimitiveComponent* OverlappedComp,
	AActor* OtherActor,
	UPrimitiveComponent* OtherComp,
	int32 OtherBodyIndex
)
{
	// Stub vacío para mantener compatibilidad con la UFUNCTION declarada en el header.
}

bool ATrafficCar::IsIntersectionTurnActive() const
{
    if (!SplineActor || !SplineActor->Spline || !IntersectionTurnFromLane.IsValid() || IntersectionTurnLane.Get() != SplineActor)
    {
        return false;
    }
    const float Len = SplineActor->Spline->GetSplineLength();
    return GetCachedDistanceAlongSpline(SplineActor->Spline) < FMath::Clamp(IntersectionExitSampleForwardCm, 150.f, Len);
}

bool ATrafficCar::GetIntersectionPathFrame(FVector& OutClosest, FVector& OutTangent) const
{
    TArray<FVector> Pts;
    BuildPlannedIntersectionPathSamples(Pts);
    if (Pts.Num() < 2)
    {
        return false;
    }
    const FVector MyPos = GetActorLocation();
    float Best = BIG_NUMBER;
    for (int32 i = 0; i + 1 < Pts.Num(); ++i)
    {
        const FVector A = Pts[i], B = Pts[i + 1];
        const FVector AB = (B - A) * FVector(1, 1, 0);
        const float L2 = AB.SizeSquared();
        if (L2 < 1.f)
        {
            continue;
        }
        const float T = FMath::Clamp(FVector::DotProduct((MyPos - A) * FVector(1, 1, 0), AB) / L2, 0.f, 1.f);
        const FVector P = A + (B - A) * T;
        const float D2 = FVector::DistSquared2D(MyPos, P);
        if (D2 < Best)
        {
            Best = D2;
            OutClosest = P;
            OutTangent = AB.GetSafeNormal();
        }
    }
    return Best < BIG_NUMBER;
}

bool ATrafficCar::GetIntersectionPathLookPoint(FVector& OutLookPoint) const
{
    OutLookPoint = FVector::ZeroVector;

    TArray<FVector> PathPts;
    BuildPlannedIntersectionPathSamples(PathPts);

    if (PathPts.Num() < 2)
    {
        return false;
    }

    const FVector MyPos = GetActorLocation();

    int32 ClosestIdx = INDEX_NONE;
    float BestDistSq = BIG_NUMBER;

    for (int32 i = 0; i < PathPts.Num(); ++i)
    {
        const float D2 = FVector::DistSquared2D(MyPos, PathPts[i]);
        if (D2 < BestDistSq)
        {
            BestDistSq = D2;
            ClosestIdx = i;
        }
    }

    if (ClosestIdx == INDEX_NONE)
    {
        return false;
    }

    float Remaining = FMath::Max(50.f, IntersectionPathLookAheadCm);

    for (int32 i = ClosestIdx; i < PathPts.Num() - 1; ++i)
    {
        const float SegmentLen = FVector::Dist2D(PathPts[i], PathPts[i + 1]);

        if (Remaining <= SegmentLen)
        {
            const float Alpha = Remaining / FMath::Max(1.f, SegmentLen);
            OutLookPoint = FMath::Lerp(PathPts[i], PathPts[i + 1], Alpha);
            return true;
        }

        Remaining -= SegmentLen;
    }

    OutLookPoint = PathPts.Last();
    return true;
}
