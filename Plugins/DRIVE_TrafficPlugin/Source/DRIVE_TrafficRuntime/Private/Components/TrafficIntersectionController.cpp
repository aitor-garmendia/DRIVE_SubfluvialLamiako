#include "Components/TrafficIntersectionController.h"
#include "EngineUtils.h"
#include "Objects/TrafficLog.h"

#include "Components/VehicleListComponent.h"
#include "Objects/SplineRoad.h"
#include "Objects/TrafficCar.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "ProfilingDebugging/CsvProfiler.h"

CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);

ATrafficIntersectionController::ATrafficIntersectionController()
{
    PrimaryActorTick.bCanEverTick = true;
}

void ATrafficIntersectionController::BeginPlay()
{
    Super::BeginPlay();
    SignedModeCache = -1;
    RouteGeoms.Reset();
    ConvertIfConvergence();
}

void ATrafficIntersectionController::ConvertIfConvergence()
{
    TArray<ASplineRoad*> In;
    ASplineRoad* Out = nullptr;
    for (const FIntersectionLaneRoute& R : AllowedRoutes)
    {
        if (!R.EntryLane || !R.ExitLane || !R.EntryLane->Spline || !R.ExitLane->Spline || (Out && Out != R.ExitLane))
        {
            return;
        }
        Out = R.ExitLane;
        In.AddUnique(R.EntryLane);
    }
    if (!Out || In.IsEmpty() || In.Num() > 4)
    {
        return;
    }
    const FVector P = Out->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
    const FVector Dir = Out->Spline->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World).GetSafeNormal2D();
    ASplineRoad* Main = nullptr;
    float MainScore = -BIG_NUMBER;
    for (ASplineRoad* E : In)
    {
        const float Len = E->Spline->GetSplineLength();
        const FVector D = E->Spline->GetDirectionAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World).GetSafeNormal2D();
        if (FVector::Dist(E->Spline->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World), P) > 250.0 || FVector::DotProduct(D, Dir) < 0.7)
        {
            return;
        }
        const FVector Start = E->Spline->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World).GetSafeNormal2D();
        const float Score = 10.f * RuleRank(E) + FVector::DotProduct(Start, Dir);
        if (Score > MainScore) { MainScore = Score; Main = E; }
    }
    for (ASplineRoad* E : In)
    {
        E->bIsIntersectionApproach = false;
        E->IntersectionController = nullptr;
        if (E == Main)
        {
            E->NextRoads = { Out };
            E->NextRoadWeights.Reset();
            continue;
        }
        // Dos carriles que salen del mismo sitio y acaban en el mismo sitio son el mismo: se usa solo el principal. Uno encima
        // de otro, sus coches se esperaban entre si para siempre.
        const FVector EStart = E->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
        if (FVector::Dist(EStart, Main->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World)) < 250.0)
        {
            E->NextRoads = { Out };
            E->NextRoadWeights.Reset();
            for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
            {
                if (It->NextRoads.Contains(E) && It->NextRoads.Contains(Main))
                {
                    It->NextRoads.Remove(E);
                    It->NextRoadWeights.Reset();
                }
            }
            continue;
        }
        E->bIsForcedMergeLane = true;
        E->MergeTargetLane = Main;
        E->LeftParallel = E->RightParallel = nullptr;
        E->MergeDecisionStartCm = E->Spline->GetSplineLength();
        E->NextRoads.Reset();
        E->NextRoadWeights.Reset();
    }
    Out->bIsIntersectionExit = false;
    Out->IntersectionController = nullptr;
    EntryLanes.Reset();
    ExitLanes.Reset();
    AllowedRoutes.Reset();
    SetActorTickEnabled(false);
}

void ATrafficIntersectionController::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, IntersectionControllers);
    Super::Tick(DeltaTime);
    if (IsSignedPriorityMode())
    {
        EvaluateSigned();
    }
    else
    {
        Evaluate();
    }
}

void ATrafficIntersectionController::RegisterApproachingVehicle(
    ATrafficCar* Car,
    ASplineRoad* Entry,
    ASplineRoad* Exit)
{
    if (!Car || !Entry || !Exit || !Entry->Spline || !GetWorld())
    {
        return;
    }

    const float LaneLen = Entry->Spline->GetSplineLength();
    const float S = Car->GetCachedDistanceAlongSpline(Entry->Spline);

    const float DistToEnd = FMath::Max(0.f, LaneLen - S);
    const float DistToStopLine = FMath::Max(0.f, DistToEnd - StopLineDistanceCm);
    const float SpeedCmps = FMath::Max(1.f, Car->GetForwardSpeedMs() * 100.f);
    const float ETA = DistToStopLine / SpeedCmps;
    const float Now = GetWorld()->GetTimeSeconds();

    FIntersectionVehicleState* State = FindState(Car);
    if (!State)
    {
        FIntersectionVehicleState NewState;
        NewState.Car = Car;
        NewState.EntryLane = Entry;
        NewState.ExitLane = Exit;
        NewState.RequestTime = Now;
        NewState.ArrivalOrder = NextArrivalOrder++;
        NewState.LastSeenTime = Now;
        NewState.ETA = ETA;
        NewState.DistanceToStopLineCm = DistToStopLine;
        NewState.bQueued = true;
        WaitingVehicles.Add(NewState);
    }
    else
    {
        State->EntryLane = Entry;
        State->ExitLane = Exit;
        State->LastSeenTime = Now;
        State->ETA = ETA;
        State->DistanceToStopLineCm = DistToStopLine;
        State->bQueued = true;
    }
}

void ATrafficIntersectionController::NotifyVehicleEntered(ATrafficCar* Car)
{
    if (!Car)
    {
        return;
    }

    VehiclesInside.AddUnique(Car);

    if (FIntersectionVehicleState* State = FindState(Car))
    {
        State->bInsideIntersection = true;
        State->bGranted = false;
        State->LastSeenTime = GetWorld() ? GetWorld()->GetTimeSeconds() : State->LastSeenTime;
    }

    if (GrantedCar == Car)
    {
        ClearGrant();
    }
}

void ATrafficIntersectionController::NotifyVehicleExited(ATrafficCar* Car)
{
    if (!Car)
    {
        return;
    }

    VehiclesInside.Remove(Car);
    WaitingVehicles.RemoveAll([Car](const FIntersectionVehicleState& S)
    {
        return S.Car == Car;
    });

    if (GrantedCar == Car)
    {
        ClearGrant();
    }
}

bool ATrafficIntersectionController::HasEnterPermission(const ATrafficCar* Car) const
{
    if (IsSignedPriorityMode())
    {
        return Car && SignedGranted.Contains(TWeakObjectPtr<const ATrafficCar>(Car));
    }
    return GrantedCar.IsValid() && GrantedCar.Get() == Car;
}

bool ATrafficIntersectionController::ShouldVehicleStop(const ATrafficCar* Car) const
{
    if (!Car)
    {
        return false;
    }

    if (HasEnterPermission(Car))
    {
        return false;
    }

    // Solo el coche cabeza del acceso debe obedecer directamente
    // la stop line. El resto debe avanzar rellenando la cola.
    return IsHeadVehicle(Car);
}

bool ATrafficIntersectionController::IsVehicleQueued(const ATrafficCar* Car) const
{
    const FIntersectionVehicleState* State = FindStateConst(Car);
    return State && State->EntryLane.IsValid() && !State->bInsideIntersection;
}

int32 ATrafficIntersectionController::GetQueueIndexForVehicle(const ATrafficCar* Car) const
{
    const FIntersectionVehicleState* MyState = FindStateConst(Car);
    if (!MyState || !MyState->EntryLane.IsValid() || MyState->bInsideIntersection)
    {
        return INDEX_NONE;
    }

    TArray<const FIntersectionVehicleState*> OrderedStates;
    BuildOrderedQueueForEntry(MyState->EntryLane.Get(), OrderedStates);

    for (int32 Index = 0; Index < OrderedStates.Num(); ++Index)
    {
        if (OrderedStates[Index] && OrderedStates[Index]->Car.Get() == Car)
        {
            return Index;
        }
    }

    return INDEX_NONE;
}

bool ATrafficIntersectionController::GetDistanceToQueueTargetCm(const ATrafficCar* Car, float& OutDistanceCm) const
{
    OutDistanceCm = BIG_NUMBER;

    const FIntersectionVehicleState* MyState = FindStateConst(Car);
    if (!MyState || !MyState->EntryLane.IsValid() || MyState->bInsideIntersection)
    {
        return false;
    }

    const ASplineRoad* EntryLane = MyState->EntryLane.Get();
    if (!EntryLane)
    {
        return false;
    }

    const float MyDistToEnd = GetDistanceToEnd(Car, EntryLane);
    if (!FMath::IsFinite(MyDistToEnd))
    {
        return false;
    }

    TArray<const FIntersectionVehicleState*> OrderedStates;
    BuildOrderedQueueForEntry(EntryLane, OrderedStates);

    const int32 QueueIndex = OrderedStates.IndexOfByPredicate([Car](const FIntersectionVehicleState* State)
    {
        return State && State->Car.Get() == Car;
    });
    if (!OrderedStates.IsValidIndex(QueueIndex))
    {
        return false;
    }

    // Coche cabeza: referencia clásica a la línea de stop.
    if (QueueIndex == 0)
    {
        const float TargetDistToEnd = StopLineDistanceCm;
        OutDistanceCm = MyDistToEnd - TargetDistToEnd;
        return true;
    }

    // Resto de coches: referencia dinámica al coche precedente,
    // no a un slot absoluto por índice.
    const FIntersectionVehicleState* PrevState = OrderedStates[QueueIndex - 1];
    if (!PrevState || !PrevState->Car.IsValid())
    {
        return false;
    }

    const ATrafficCar* PrevCar = PrevState->Car.Get();
    const float PrevDistToEnd = GetDistanceToEnd(PrevCar, EntryLane);
    if (!FMath::IsFinite(PrevDistToEnd))
    {
        return false;
    }

    const float PrevHalfLen = PrevCar ? PrevCar->GetHalfVehicleLengthCm() : 225.f;
    const float MyHalfLen   = Car ? Car->GetHalfVehicleLengthCm() : 225.f;
    const float BumperGap   = FMath::Max(60.f, QueueBumperGapCm);

    // Distancia centro-a-centro equivalente a:
    // mitad del de delante + hueco entre coches + mitad del mío
    const float DesiredCenterSpacing = PrevHalfLen + BumperGap + MyHalfLen;

    const float TargetDistToEnd = PrevDistToEnd + DesiredCenterSpacing;

    OutDistanceCm = MyDistToEnd - TargetDistToEnd;
    return true;
}

void ATrafficIntersectionController::CleanupInvalidStates()
{
    const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

    VehiclesInside.RemoveAll([](const TWeakObjectPtr<ATrafficCar>& CarPtr)
    {
        return !CarPtr.IsValid();
    });

    WaitingVehicles.RemoveAll([Now](const FIntersectionVehicleState& S)
    {
        return !S.Car.IsValid()
            || !S.EntryLane.IsValid()
            || !S.ExitLane.IsValid()
            || (Now - S.LastSeenTime) > 3.0f;
    });
}

void ATrafficIntersectionController::ClearGrant()
{
    for (FIntersectionVehicleState& State : WaitingVehicles)
    {
        State.bGranted = false;
    }

    GrantedCar = nullptr;
    GrantedEntryLane = nullptr;
    GrantedExitLane = nullptr;
    GrantStartTime = -BIG_NUMBER;
    LastGrantReleasedTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -BIG_NUMBER;
}

bool ATrafficIntersectionController::IsGrantedCarStillValid() const
{
    if (!GrantedCar.IsValid() || !GrantedEntryLane.IsValid() || !GrantedExitLane.IsValid())
    {
        return false;
    }

    const FIntersectionVehicleState* State = FindStateConst(GrantedCar.Get());
    if (!State)
    {
        return false;
    }

    return State->EntryLane == GrantedEntryLane
        && State->ExitLane == GrantedExitLane
        && !State->bInsideIntersection;
}

bool ATrafficIntersectionController::IsGrantedCarStillHeadOfEntry() const
{
    if (!GrantedCar.IsValid() || !GrantedEntryLane.IsValid())
    {
        return false;
    }

    return GetHeadVehicleForEntry(GrantedEntryLane.Get()) == GrantedCar.Get();
}

bool ATrafficIntersectionController::HasGrantedCarTimedOut() const
{
    if (!GrantedCar.IsValid() || !GetWorld())
    {
        return false;
    }

    const float Now = GetWorld()->GetTimeSeconds();
    return (Now - GrantStartTime) > FMath::Max(0.1f, GrantTimeoutSec);
}

int32 ATrafficIntersectionController::FindEntryIndex(const ASplineRoad* Entry) const
{
    return EntryLanes.IndexOfByPredicate([Entry](const ASplineRoad* Lane)
    {
        return Lane == Entry;
    });
}

bool ATrafficIntersectionController::IsCarCloseEnoughToStopLine(const FIntersectionVehicleState& State) const
{
    if (!State.Car.IsValid())
    {
        return false;
    }

    const float SpeedMs = FMath::Abs(State.Car->GetForwardSpeedMs());

    const float EffectiveTolerance = FMath::Max3(
        380.f,
        GrantStopLineToleranceCm,
        GrantApproachToleranceCm
    );

    // Aceptamos al coche cabeza cuando ya está claramente asentado
    // en la zona final de aproximación, aunque no haya llegado
    // milimétricamente a la stop line.
    return State.DistanceToStopLineCm <= EffectiveTolerance
        && SpeedMs <= FMath::Max(1.2f, RequiredStoppedSpeedMs + 0.3f);
}

FIntersectionVehicleState* ATrafficIntersectionController::ChooseNextVehicleToGrant()
{
    TArray<FIntersectionVehicleState*> Candidates;

    for (FIntersectionVehicleState& State : WaitingVehicles)
    {
        if (IsStateEligible(State))
        {
            Candidates.Add(&State);
        }
    }

    if (Candidates.Num() == 0)
    {
        return nullptr;
    }

    FIntersectionVehicleState* Best = Candidates[0];

    for (int32 i = 1; i < Candidates.Num(); ++i)
    {
        FIntersectionVehicleState* Current = Candidates[i];
        if (!Best || !Current)
        {
            continue;
        }

        if (ShouldAWinOverB(*Current, *Best))
        {
            Best = Current;
        }
    }

    if (bDebugController && Best && Best->Car.IsValid())
    {
        UE_LOG(LogTrafficCar, Log,
            TEXT("[IntersectionController] Grant -> %s | Entry=%s | Exit=%s | Arrival=%d"),
            *GetNameSafe(Best->Car.Get()),
            *GetNameSafe(Best->EntryLane.Get()),
            *GetNameSafe(Best->ExitLane.Get()),
            Best->ArrivalOrder);
    }

    return Best;
}

void ATrafficIntersectionController::Evaluate()
{
    CleanupInvalidStates();

    for (FIntersectionVehicleState& State : WaitingVehicles)
    {
        State.bGranted = false;
    }

    if (bOnlyOneCarInsideAtATime && VehiclesInside.Num() > 0)
    {
        return;
    }

    if (GrantedCar.IsValid())
    {
        if (!IsGrantedCarStillValid() || !IsGrantedCarStillHeadOfEntry() || HasGrantedCarTimedOut())
        {
            ClearGrant();
        }
        else
        {
            const FIntersectionLaneRoute* Route = FindRoute(GrantedEntryLane.Get(), GrantedExitLane.Get());

            if (!Route || !IsExitFree(Route->ExitLane, Route->MinExitFreeSpaceCm))
            {
                ClearGrant();
            }
            else
            {
                if (FIntersectionVehicleState* State = FindState(GrantedCar.Get()))
                {
                    State->bGranted = true;
                }
                return;
            }
        }
    }

    if (GetWorld())
    {
        const float Now = GetWorld()->GetTimeSeconds();
        if ((Now - LastGrantReleasedTime) < RegrantCooldownSec)
        {
            return;
        }
    }

    FIntersectionVehicleState* Chosen = ChooseNextVehicleToGrant();
    if (!Chosen || !Chosen->Car.IsValid())
    {
        return;
    }

    GrantedCar = Chosen->Car;
    GrantedEntryLane = Chosen->EntryLane;
    GrantedExitLane = Chosen->ExitLane;
    GrantStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
    Chosen->bGranted = true;

    LastGrantedEntryIndex = FindEntryIndex(GrantedEntryLane.Get());
}

void ATrafficIntersectionController::BuildOrderedQueueForEntry(
    const ASplineRoad* Entry,
    TArray<const FIntersectionVehicleState*>& OutStates) const
{
    OutStates.Reset();

    if (!Entry)
    {
        return;
    }

    for (const FIntersectionVehicleState& State : WaitingVehicles)
    {
        if (State.EntryLane.Get() != Entry)
        {
            continue;
        }

        if (!State.Car.IsValid() || State.bInsideIntersection)
        {
            continue;
        }

        OutStates.Add(&State);
    }

    if (OutStates.Num() < 2)
    {
        return;
    }

    // La distancia de cada coche se calcula una vez, antes de ordenar. Antes se buscaba en la spline en cada comparacion,
    // y cada coche de la cola la ordena varias veces por fotograma: con 30 esperando, 94 ms por fotograma.
    TMap<const FIntersectionVehicleState*, float, TInlineSetAllocator<32>> Dist;
    Dist.Reserve(OutStates.Num());
    for (const FIntersectionVehicleState* State : OutStates)
    {
        Dist.Add(State, GetDistanceToEnd(State->Car.Get(), Entry));
    }

    OutStates.Sort([&Dist](const FIntersectionVehicleState& A, const FIntersectionVehicleState& B)
    {
        const float DistA = Dist.FindChecked(&A);
        const float DistB = Dist.FindChecked(&B);

        if (!FMath::IsNearlyEqual(DistA, DistB, 1.0f))
        {
            return DistA < DistB;
        }

        if (A.ArrivalOrder != B.ArrivalOrder)
        {
            return A.ArrivalOrder < B.ArrivalOrder;
        }

        return A.RequestTime < B.RequestTime;
    });
}

ATrafficCar* ATrafficIntersectionController::GetHeadVehicleForEntry(ASplineRoad* Entry) const
{
    // Solo hace falta el primero: un repaso, sin ordenar la cola entera (mismo criterio que BuildOrderedQueueForEntry).
    const FIntersectionVehicleState* Best = nullptr;
    float BestDist = BIG_NUMBER;
    for (const FIntersectionVehicleState& State : WaitingVehicles)
    {
        if (!Entry || State.EntryLane.Get() != Entry || !State.Car.IsValid() || State.bInsideIntersection)
        {
            continue;
        }
        const float Dist = GetDistanceToEnd(State.Car.Get(), Entry);
        const bool bTie = Best && FMath::IsNearlyEqual(Dist, BestDist, 1.0f);
        const bool bWins = !Best || (bTie
            ? (State.ArrivalOrder != Best->ArrivalOrder ? State.ArrivalOrder < Best->ArrivalOrder : State.RequestTime < Best->RequestTime)
            : Dist < BestDist);
        if (bWins)
        {
            Best = &State;
            BestDist = Dist;
        }
    }

    return Best ? Best->Car.Get() : nullptr;
}

float ATrafficIntersectionController::GetDistanceToEnd(const ATrafficCar* Car, const ASplineRoad* Lane) const
{
    if (!Car || !Lane || !Lane->Spline)
    {
        return BIG_NUMBER;
    }

    return FMath::Max(0.f, Lane->Spline->GetSplineLength() - Car->GetCachedDistanceAlongSpline(Lane->Spline));
}

bool ATrafficIntersectionController::IsRouteAllowed(ASplineRoad* Entry, ASplineRoad* Exit) const
{
    return FindRoute(Entry, Exit) != nullptr;
}

const FIntersectionLaneRoute* ATrafficIntersectionController::FindRoute(
    const ASplineRoad* Entry,
    const ASplineRoad* Exit) const
{
    for (const FIntersectionLaneRoute& R : AllowedRoutes)
    {
        if (R.EntryLane == Entry && R.ExitLane == Exit)
        {
            return &R;
        }
    }

    return nullptr;
}

bool ATrafficIntersectionController::IsExitFree(ASplineRoad* Exit, float MinSpace) const
{
    if (!Exit || !Exit->VehicleList || !Exit->Spline)
    {
        return false;
    }

    AActor* Pred = nullptr;
    AActor* Succ = nullptr;
    Exit->VehicleList->GetNeighborsByDistance(0.f, Pred, Succ);

    if (!Succ)
    {
        return true;
    }

    const ATrafficCar* SuccCar = Cast<ATrafficCar>(Succ);
    const float SuccV = SuccCar ? FMath::Max(0.f, SuccCar->GetForwardSpeedMs()) : 0.f;
    const float AheadCm = SuccV * 100.f * ExitClearLookaheadSec;
    if (SuccV > 2.f)
    {
        MinSpace = FMath::Min(MinSpace, ExitMovingLeaderMinSpaceCm);
    }

    float RearS = 0.f;
    float FrontS = 0.f;

    if (Exit->VehicleList->GetVehicleBounds(Succ, RearS, FrontS))
    {
        return RearS + AheadCm >= MinSpace;
    }

    float Dist = 0.f;
    if (!Exit->VehicleList->GetDistanceOf(Succ, Dist))
    {
        return true;
    }

    return Dist + AheadCm >= MinSpace;
}

FIntersectionVehicleState* ATrafficIntersectionController::FindState(ATrafficCar* Car)
{
    for (FIntersectionVehicleState& S : WaitingVehicles)
    {
        if (S.Car.Get() == Car)
        {
            return &S;
        }
    }

    return nullptr;
}

const FIntersectionVehicleState* ATrafficIntersectionController::FindStateConst(const ATrafficCar* Car) const
{
    for (const FIntersectionVehicleState& S : WaitingVehicles)
    {
        if (S.Car.Get() == Car)
        {
            return &S;
        }
    }

    return nullptr;
}

bool ATrafficIntersectionController::IsStateEligible(const FIntersectionVehicleState& State) const
{
    auto LogReject = [&](const TCHAR* Reason)
    {
        if (!bDebugController || !State.Car.IsValid())
        {
            return;
        }
    };

    if (!State.Car.IsValid() || !State.EntryLane.IsValid() || !State.ExitLane.IsValid())
    {
        LogReject(TEXT("invalid_state"));
        return false;
    }

    if (State.bInsideIntersection)
    {
        LogReject(TEXT("already_inside"));
        return false;
    }

    ATrafficCar* Head = GetHeadVehicleForEntry(State.EntryLane.Get());
    if (Head != State.Car.Get())
    {
        LogReject(TEXT("not_head"));
        return false;
    }

    const FIntersectionLaneRoute* Route = FindRoute(State.EntryLane.Get(), State.ExitLane.Get());
    if (!Route)
    {
        LogReject(TEXT("route_not_allowed"));
        return false;
    }

    if (!IsExitFree(Route->ExitLane, Route->MinExitFreeSpaceCm))
    {
        LogReject(TEXT("exit_blocked"));
        return false;
    }

    if (!IsCarCloseEnoughToStopLine(State))
    {
        LogReject(TEXT("too_far_or_too_fast"));
        return false;
    }

    return true;
}

bool ATrafficIntersectionController::HasPriorityByTrafficRules(
    const FIntersectionVehicleState& A,
    const FIntersectionVehicleState& B) const
{
    if (!A.Car.IsValid() || !B.Car.IsValid())
    {
        return false;
    }

    const ATrafficCar* CarA = A.Car.Get();
    const ATrafficCar* CarB = B.Car.Get();

    if (!CarA->PathsConflictAtIntersection(CarB))
    {
        return true;
    }

    return CarA->HasPriorityOver(CarB);
}

bool ATrafficIntersectionController::ShouldAWinOverB(
    const FIntersectionVehicleState& A,
    const FIntersectionVehicleState& B) const
{
    const bool bAOverB = HasPriorityByTrafficRules(A, B);
    const bool bBOverA = HasPriorityByTrafficRules(B, A);

    if (bAOverB && !bBOverA)
    {
        return true;
    }

    if (bBOverA && !bAOverB)
    {
        return false;
    }

    if (bUseRoundRobinBetweenEntries &&
        A.EntryLane.IsValid() &&
        B.EntryLane.IsValid() &&
        A.EntryLane.Get() != B.EntryLane.Get() &&
        EntryLanes.Num() > 1 &&
        LastGrantedEntryIndex != INDEX_NONE)
    {
        auto ComputeRRDistance = [this](const ASplineRoad* Entry) -> int32
        {
            const int32 EntryIdx = FindEntryIndex(Entry);
            if (EntryIdx == INDEX_NONE || EntryLanes.Num() <= 0)
            {
                return INDEX_NONE;
            }

            const int32 N = EntryLanes.Num();
            int32 Dist = (EntryIdx - LastGrantedEntryIndex + N) % N;

            if (Dist == 0)
            {
                Dist = N;
            }

            return Dist;
        };

        const int32 RR_A = ComputeRRDistance(A.EntryLane.Get());
        const int32 RR_B = ComputeRRDistance(B.EntryLane.Get());

        if (RR_A != INDEX_NONE && RR_B != INDEX_NONE && RR_A != RR_B)
        {
            return RR_A < RR_B;
        }
    }

    if (A.ArrivalOrder != B.ArrivalOrder)
    {
        return A.ArrivalOrder < B.ArrivalOrder;
    }

    return A.RequestTime < B.RequestTime;
}

bool ATrafficIntersectionController::IsHeadVehicle(const ATrafficCar* Car) const
{
    if (!Car)
    {
        return false;
    }

    const FIntersectionVehicleState* State = FindStateConst(Car);
    if (!State || !State->EntryLane.IsValid() || State->bInsideIntersection)
    {
        return false;
    }

    return GetHeadVehicleForEntry(State->EntryLane.Get()) == Car;
}
// =====================================================================================
// Modo senalizado: via con prioridad / ceda el paso (R-1) / stop (R-2)
// =====================================================================================

bool ATrafficIntersectionController::IsSignedPriorityMode() const
{
    if (bAlwaysSignedMode)
    {
        return true;
    }
    if (SignedModeCache >= 0)
    {
        return SignedModeCache != 0;
    }
    bool bSigned = false;
    for (const ASplineRoad* Entry : EntryLanes)
    {
        if (Entry && Entry->ApproachRule != ETrafficApproachRule::Default)
        {
            bSigned = true;
            break;
        }
    }
    const_cast<ATrafficIntersectionController*>(this)->SignedModeCache = bSigned ? 1 : 0;
    return bSigned;
}

int32 ATrafficIntersectionController::RuleRank(const ASplineRoad* Entry)
{
    // Mayor = mas prioridad. Sin senalizar dentro de un cruce senalizado se trata como ceda.
    return (Entry && Entry->ApproachRule == ETrafficApproachRule::Priority) ? 2 : 1;
}

namespace
{
    // Tipo de giro con el convenio de UE (mano izquierda: CrossZ > 0 = derecha).
    EIntersectionTurnType RouteTurn(const ASplineRoad* Entry, const ASplineRoad* Exit)
    {
        if (!Entry || !Exit || !Entry->Spline || !Exit->Spline)
        {
            return EIntersectionTurnType::Unknown;
        }
        const float Len = Entry->Spline->GetSplineLength();
        const FVector A = Entry->Spline->GetDirectionAtDistanceAlongSpline(FMath::Max(0.f, Len - 100.f), ESplineCoordinateSpace::World).GetSafeNormal2D();
        const FVector B = Exit->Spline->GetDirectionAtDistanceAlongSpline(FMath::Min(100.f, Exit->Spline->GetSplineLength()), ESplineCoordinateSpace::World).GetSafeNormal2D();
        if (FVector::DotProduct(A, B) > 0.75f)
        {
            return EIntersectionTurnType::Straight;
        }
        return FVector::CrossProduct(A, B).Z > 0.f ? EIntersectionTurnType::Right : EIntersectionTurnType::Left;
    }

    float SegSegDist2D(const FVector& P1, const FVector& Q1, const FVector& P2, const FVector& Q2)
    {
        const FVector2D a(P1.X, P1.Y), b(Q1.X, Q1.Y), c(P2.X, P2.Y), d(Q2.X, Q2.Y);
        auto Cross = [](const FVector2D& u, const FVector2D& v) { return u.X * v.Y - u.Y * v.X; };
        const FVector2D r = b - a, q = d - c;
        const float den = Cross(r, q);
        if (FMath::Abs(den) > KINDA_SMALL_NUMBER)
        {
            const float t = Cross(c - a, q) / den;
            const float u = Cross(c - a, r) / den;
            if (t >= 0.f && t <= 1.f && u >= 0.f && u <= 1.f)
            {
                return 0.f;
            }
        }
        auto PtSeg = [](const FVector2D& p, const FVector2D& s0, const FVector2D& s1)
        {
            const FVector2D e = s1 - s0;
            const float L2 = e.SizeSquared();
            const float t = L2 > KINDA_SMALL_NUMBER ? FMath::Clamp(FVector2D::DotProduct(p - s0, e) / L2, 0.f, 1.f) : 0.f;
            return FVector2D::Distance(p, s0 + e * t);
        };
        return FMath::Min(FMath::Min(PtSeg(a, c, d), PtSeg(b, c, d)), FMath::Min(PtSeg(c, a, b), PtSeg(d, a, b)));
    }
}

const ATrafficIntersectionController::FRouteGeom* ATrafficIntersectionController::GetRouteGeom(const ASplineRoad* Entry, const ASplineRoad* Exit)
{
    for (const FRouteGeom& G : RouteGeoms)
    {
        if (G.Entry.Get() == Entry && G.Exit.Get() == Exit)
        {
            return &G;
        }
    }
    if (!Entry || !Exit || !Entry->Spline || !Exit->Spline)
    {
        return nullptr;
    }

    // Recorrido explicito (red importada): se usa tal cual, con el radio minimo medido cada ~3 puntos.
    TArray<FVector> Explicit;
    if (GetRoutePath(Entry, Exit, Explicit))
    {
        FRouteGeom G;
        G.Entry = const_cast<ASplineRoad*>(Entry);
        G.Exit = const_cast<ASplineRoad*>(Exit);
        G.Points = Explicit;
        const int32 K = FMath::Max(1, Explicit.Num() / 12);
        for (int32 i = K; i + K < Explicit.Num(); i += K)
        {
            const FVector A = Explicit[i - K], B = Explicit[i], Cc = Explicit[i + K];
            const float a = FVector::Dist2D(B, Cc), b = FVector::Dist2D(A, Cc), c = FVector::Dist2D(A, B);
            const float Cross = FMath::Abs((B.X - A.X) * (Cc.Y - A.Y) - (B.Y - A.Y) * (Cc.X - A.X));
            if (Cross > KINDA_SMALL_NUMBER)
            {
                G.MinRadiusCm = FMath::Min(G.MinRadiusCm, a * b * c / (2.f * Cross));
            }
        }
        RouteGeoms.Add(MoveTemp(G));
        return &RouteGeoms.Last();
    }

    // Recorrido interior: cuadratica entre el final de la entrada y el inicio de la salida, con
    // el punto de control en el cruce de las dos tangentes (o el punto medio si van paralelas).
    const float Len = Entry->Spline->GetSplineLength();
    const FVector P0 = Entry->Spline->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World);
    const FVector D0 = Entry->Spline->GetDirectionAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World).GetSafeNormal2D();
    const FVector P2 = Exit->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
    const FVector D2 = Exit->Spline->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World).GetSafeNormal2D();

    FVector C = (P0 + P2) * 0.5f;
    const float Den = D0.X * D2.Y - D0.Y * D2.X;
    if (FMath::Abs(Den) > 0.05f)
    {
        const FVector W = P2 - P0;
        const float T = (W.X * D2.Y - W.Y * D2.X) / Den;
        if (T > 0.f)
        {
            C = P0 + D0 * T;
        }
    }

    FRouteGeom G;
    G.Entry = const_cast<ASplineRoad*>(Entry);
    G.Exit = const_cast<ASplineRoad*>(Exit);
    constexpr int32 N = 16;
    for (int32 i = 0; i <= N; ++i)
    {
        const float t = float(i) / N;
        G.Points.Add(FMath::Lerp(FMath::Lerp(P0, C, t), FMath::Lerp(C, P2, t), t));
    }
    // Radio minimo: circunferencia por cada tres puntos consecutivos (R = abc / 4*Area).
    for (int32 i = 1; i + 1 < G.Points.Num(); ++i)
    {
        const FVector A = G.Points[i - 1], B = G.Points[i], Cc = G.Points[i + 1];
        const float a = FVector::Dist2D(B, Cc), b = FVector::Dist2D(A, Cc), c = FVector::Dist2D(A, B);
        const float Cross = FMath::Abs((B.X - A.X) * (Cc.Y - A.Y) - (B.Y - A.Y) * (Cc.X - A.X));
        if (Cross > KINDA_SMALL_NUMBER)
        {
            G.MinRadiusCm = FMath::Min(G.MinRadiusCm, a * b * c / (2.f * Cross));
        }
    }
    RouteGeoms.Add(MoveTemp(G));
    return &RouteGeoms.Last();
}

bool ATrafficIntersectionController::GetRoutePath(const ASplineRoad* Entry, const ASplineRoad* Exit, TArray<FVector>& OutPoints) const
{
    for (const FIntersectionLaneRoute& R : AllowedRoutes)
    {
        if (R.EntryLane == Entry && R.ExitLane == Exit && R.PathPoints.Num() >= 2)
        {
            OutPoints = R.PathPoints;
            return true;
        }
    }
    return false;
}

float ATrafficIntersectionController::GetRouteMinRadiusCm(const ASplineRoad* Entry, const ASplineRoad* Exit)
{
    const FRouteGeom* G = GetRouteGeom(Entry, Exit);
    return G ? G->MinRadiusCm : BIG_NUMBER;
}

bool ATrafficIntersectionController::RoutesConflict(const ASplineRoad* EntryA, const ASplineRoad* ExitA, const ASplineRoad* EntryB, const ASplineRoad* ExitB)
{
    if (!EntryA || !EntryB || EntryA == EntryB)
    {
        return false;
    }
    if (ExitA && ExitA == ExitB)
    {
        return true; // convergen en el mismo carril de salida
    }
    // GetRouteGeom puede reasignar el array: copiar los puntos.
    const FRouteGeom* A = GetRouteGeom(EntryA, ExitA);
    if (!A)
    {
        return true;
    }
    const TArray<FVector> PA = A->Points;
    const FRouteGeom* B = GetRouteGeom(EntryB, ExitB);
    if (!B)
    {
        return true;
    }
    const TArray<FVector> PB = B->Points;

    for (int32 i = 0; i + 1 < PA.Num(); ++i)
    {
        for (int32 j = 0; j + 1 < PB.Num(); ++j)
        {
            if (SegSegDist2D(PA[i], PA[i + 1], PB[j], PB[j + 1]) < RouteConflictDistanceCm)
            {
                return true;
            }
        }
    }
    return false;
}

bool ATrafficIntersectionController::GetConflictZoneOnB(const ASplineRoad* EntryA, const ASplineRoad* ExitA,
    const ASplineRoad* EntryB, const ASplineRoad* ExitB, float& OutArcStartB, float& OutArcEndB)
{
    OutArcStartB = 0.f;
    OutArcEndB = 0.f;
    if (!EntryA || !EntryB || EntryA == EntryB)
    {
        return false;
    }
    const FRouteGeom* A = GetRouteGeom(EntryA, ExitA);
    if (!A)
    {
        return false;
    }
    const TArray<FVector> PA = A->Points;
    const FRouteGeom* B = GetRouteGeom(EntryB, ExitB);
    if (!B)
    {
        return false;
    }
    const TArray<FVector> PB = B->Points;

    bool bAny = false;
    float Arc = 0.f;
    for (int32 j = 0; j + 1 < PB.Num(); ++j)
    {
        const float SegLen = FVector::Dist2D(PB[j], PB[j + 1]);
        for (int32 i = 0; i + 1 < PA.Num(); ++i)
        {
            if (SegSegDist2D(PA[i], PA[i + 1], PB[j], PB[j + 1]) < RouteConflictDistanceCm)
            {
                if (!bAny)
                {
                    OutArcStartB = Arc;
                }
                bAny = true;
                OutArcEndB = Arc + SegLen;
                break;
            }
        }
        Arc += SegLen;
    }
    // Misma salida: convergen al final del recorrido de B.
    if (!bAny && ExitA && ExitA == ExitB)
    {
        bAny = true;
        OutArcStartB = Arc;
        OutArcEndB = Arc;
    }
    return bAny;
}

float ATrafficIntersectionController::GetProgressAlongRoute(const ASplineRoad* Entry, const ASplineRoad* Exit, const FVector& Pos)
{
    const FRouteGeom* G = GetRouteGeom(Entry, Exit);
    if (!G || G->Points.Num() < 2)
    {
        return 0.f;
    }
    float Best = BIG_NUMBER;
    float BestArc = 0.f;
    float Arc = 0.f;
    for (int32 i = 0; i + 1 < G->Points.Num(); ++i)
    {
        const FVector A = G->Points[i];
        const FVector AB = (G->Points[i + 1] - A) * FVector(1, 1, 0);
        const float L2 = AB.SizeSquared();
        const float SegLen = FMath::Sqrt(L2);
        const float T = L2 > 1.f ? FMath::Clamp(FVector::DotProduct((Pos - A) * FVector(1, 1, 0), AB) / L2, 0.f, 1.f) : 0.f;
        const float D2 = FVector::DistSquared2D(Pos, A + AB * T);
        if (D2 < Best)
        {
            Best = D2;
            BestArc = Arc + T * SegLen;
        }
        Arc += SegLen;
    }
    // Pasado el final del recorrido (ya en el carril de salida): sumar lo que lleva mas alla del ultimo punto.
    if (BestArc >= Arc - 1.f)
    {
        const FVector Last = G->Points.Last();
        const FVector Dir = (G->Points.Last() - G->Points[G->Points.Num() - 2]).GetSafeNormal2D();
        BestArc = Arc + FMath::Max(0.f, FVector::DotProduct((Pos - Last) * FVector(1, 1, 0), Dir));
    }
    return BestArc;
}

FString ATrafficIntersectionController::GetSignedBlockReason(const ATrafficCar* Car) const
{
    const FString* R = SignedBlockReason.Find(Car);
    return R ? *R : FString();
}

float ATrafficIntersectionController::CriticalGapFor(const ASplineRoad* Entry, const ASplineRoad* Exit) const
{
    switch (RouteTurn(Entry, Exit))
    {
    case EIntersectionTurnType::Right:    return CriticalGapRightSec;
    case EIntersectionTurnType::Straight: return CriticalGapStraightSec;
    default:                              return RuleRank(Entry) >= 2 ? CriticalGapMajorLeftSec : CriticalGapLeftSec;
    }
}

void ATrafficIntersectionController::EvaluateSigned()
{
    CleanupInvalidStates();

    UWorld* World = GetWorld();
    UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
    if (!World)
    {
        return;
    }

    TSet<TWeakObjectPtr<const ATrafficCar>> PrevGranted = MoveTemp(SignedGranted);
    SignedGranted.Reset();
    SignedBlockReason.Reset();
    const auto Short = [](const AActor* A) { return GetNameSafe(A).Replace(TEXT("BP_TrafficCar_"), TEXT("")); };

    // Salidas posibles de cada entrada (para coches que aun no han elegido recorrido).
    auto ExitsOf = [this](const ASplineRoad* Entry, TArray<const ASplineRoad*>& Out)
    {
        Out.Reset();
        for (const FIntersectionLaneRoute& R : AllowedRoutes)
        {
            if (R.EntryLane == Entry && R.ExitLane)
            {
                Out.AddUnique(R.ExitLane);
            }
        }
    };

    TArray<const ASplineRoad*> OtherExits;
    TArray<ATrafficCar*> Cars;

    for (FIntersectionVehicleState& S : WaitingVehicles)
    {
        S.bGranted = false;
        ATrafficCar* Car = S.Car.Get();
        ASplineRoad* Entry = S.EntryLane.Get();
        ASplineRoad* Exit = S.ExitLane.Get();
        if (!Car || !Entry || !Exit || S.bInsideIntersection)
        {
            continue;
        }

        const int32 MyRank = RuleRank(Entry);
        const bool bHead = GetHeadVehicleForEntry(Entry) == Car;

        if (!bHead)
        {
            // En la via con prioridad los de detras siguen a su lider; en ceda/stop hacen cola.
            if (MyRank >= 2)
            {
                S.bGranted = true;
                SignedGranted.Add(Car);
            }
            continue;
        }

        const float SpeedMs = FMath::Abs(Car->GetForwardSpeedMs());
        // Ya comprometido (concedido y cerca de la linea, en marcha): solo se retira ante riesgo claro. Si ademas ya
        // no puede parar antes de la linea con una frenada comoda (3 m/s2), conserva el permiso: retirarselo lo deja
        // frenando a fondo pasada la linea (y luego vuelve a arrancar y a parar). Distancias desde el morro.
        const float FrontToLineCm = S.DistanceToStopLineCm - Car->VehicleLengthCm * 0.5f;
        const float StopDistCm = FMath::Square(SpeedMs * 100.f) / (2.f * 300.f);
        const bool bWasGranted = PrevGranted.Contains(Car);
        const bool bCommitted = bWasGranted && SpeedMs > 1.f && FrontToLineCm < FMath::Max(300.f, StopDistCm + 100.f);
        const bool bCannotStop = bWasGranted && SpeedMs > 1.f && FrontToLineCm < StopDistCm;

        // Salida ocupada y limites de velocidad/distancia para conceder: solo para permisos nuevos o coches que aun
        // pueden parar. Antes se aplicaban tambien al que ya no podia parar (el de delante, que acababa de cruzar,
        // "ocupaba" la salida, o el coche iba a 15 km/h): perdia el permiso a 20 cm de la linea, frenaba a fondo y se
        // quedaba parado dentro del cruce.
        const FIntersectionLaneRoute* Route = FindRoute(Entry, Exit);
        if (!Route || (!bCannotStop && !IsExitFree(Route->ExitLane, Route->MinExitFreeSpaceCm)))
        {
            SignedBlockReason.Add(Car, TEXT("salida_ocupada"));
            continue;
        }

        if (Entry->ApproachRule == ETrafficApproachRule::Stop)
        {
            if (!bCommitted && (S.DistanceToStopLineCm > 400.f || SpeedMs > StopRequiredSpeedMs))
            {
                SignedBlockReason.Add(Car, TEXT("stop"));
                continue;
            }
        }
        else if (MyRank < 2 && !bCommitted && (S.DistanceToStopLineCm > YieldGrantDistanceCm || SpeedMs > YieldMaxGrantSpeedMs))
        {
            SignedBlockReason.Add(Car, TEXT("lejos_o_rapido"));
            continue;
        }

        const EIntersectionTurnType MyTurn = RouteTurn(Entry, Exit);
        // Hueco critico de referencia (HCM) por el del conductor (variacion entre conductores; 1 sin perfil).
        const float Gap = CriticalGapFor(Entry, Exit) * Car->GetDriverGapFactor();
        // El hueco critico es desde parado en la linea. Si aun no esta en ella (viene rodando, o es el siguiente de la cola
        // y acaba de quedar primero), el hueco tiene que durar ademas lo que tarda en llegar: es el tiempo de seguimiento
        // de HCM (tc + tf para el segundo coche). Antes se le daba paso a 20 m con el hueco justo y entraba con la mitad.
        // Estimado acelerando (~2 m/s2) hasta la velocidad de entrada a un giro: con distancia / velocidad actual, el de
        // la cola que avanzaba a 1 m/s "tardaba" 7 s, necesitaba 10,5 s de hueco y acababa parando en la linea.
        const float MyV0 = SpeedMs * 100.f;
        const float MyVC = FMath::Max(MyV0, 420.f);
        constexpr float ALead = 200.f;
        const float MyTA = (MyVC - MyV0) / ALead;
        const float MyDA = MyV0 * MyTA + 0.5f * ALead * MyTA * MyTA;
        auto MyTimeToCover = [&](float D)
        {
            return D <= MyDA ? (FMath::Sqrt(MyV0 * MyV0 + 2.f * ALead * D) - MyV0) / ALead : MyTA + (D - MyDA) / MyVC;
        };
        const float MyLeadSec = FrontToLineCm > 100.f ? FMath::Min(MyTimeToCover(FrontToLineCm), 6.f) : 0.f;
        // Histeresis: el hueco se acepto al conceder el paso; lo que se consume mientras arranca ya estaba contado (hasta
        // la mitad del hueco, como el comprometido). Sin esto, el que recibia paso con 6,5 s exactos seguia parado a la
        // decima siguiente, el hueco era ya de 6,3 s y se le retiraba: nunca aprovechaba un hueco justo (un tercio de los
        // permisos de la secundaria se retiraban asi). Solo se retira si aparece algo peor de lo previsto.
        float HoldSec = 0.f;
        if (bWasGranted)
        {
            if (const float* T0 = SignedGrantTime.Find(Car))
            {
                HoldSec = FMath::Clamp(World->GetTimeSeconds() - *T0 + 0.3f, 0.f, Gap * 0.5f);
            }
        }
        const float GapNeeded = bCannotStop ? 0.f : (bCommitted ? Gap * 0.5f : FMath::Max(Gap * 0.5f, Gap + MyLeadSec - HoldSec));

        bool bBlocked = false;

        // 1) Nadie con recorrido incompatible dentro del cruce, salvo el que ya ha rebasado la zona donde se cruzan los
        //    dos recorridos (con su media longitud y un metro de margen): antes bloqueaba hasta salir de la caja, 2-3 s
        //    mas, y el hueco necesario pasaba de 6,5 s a ~9 s. Si vamos al mismo carril de salida, la zona acaba donde
        //    convergen: pasado ese punto va delante de mi y lo sigo con el IDM y el sensor. No basta con que ya este en
        //    mi carril de salida: cambia de carril en la linea y aun cruza la caja (un recto a 17 km/h y uno de la
        //    secundaria girando llegaban a la vez a la incorporacion y el segundo se quedaba parado dentro).
        for (const FIntersectionVehicleState& I : WaitingVehicles)
        {
            const ATrafficCar* InsideCar = I.Car.Get();
            float ConflictStartCm = 0.f, ConflictEndCm = 0.f;
            if (I.bInsideIntersection && InsideCar && I.EntryLane.Get() != Entry &&
                GetConflictZoneOnB(Entry, Exit, I.EntryLane.Get(), I.ExitLane.Get(), ConflictStartCm, ConflictEndCm))
            {
                const float Progress = GetProgressAlongRoute(I.EntryLane.Get(), I.ExitLane.Get(), InsideCar->GetActorLocation());
                const float ClearArc = ConflictEndCm + InsideCar->VehicleLengthCm * 0.5f + 100.f;
                if (Progress > ClearArc)
                {
                    continue;
                }
                // Aun no la ha rebasado, pero lo hara antes de que yo llegue (acelerando desde donde estoy). Exigir que
                // la rebasara antes de dar paso hacia la misma salida dejaba la secundaria en la mitad.
                const float VIn = FMath::Max(0.f, InsideCar->GetForwardSpeedMs() * 100.f);
                float MyStartCm = 0.f, MyEndCm = 0.f;
                if (VIn > 300.f && GetConflictZoneOnB(I.EntryLane.Get(), I.ExitLane.Get(), Entry, Exit, MyStartCm, MyEndCm) &&
                    (ClearArc - Progress) / VIn + InsideClearMarginSec <= MyTimeToCover(FMath::Max(0.f, FrontToLineCm) + MyStartCm))
                {
                    continue;
                }
                bBlocked = true;
                SignedBlockReason.Add(Car, FString::Printf(TEXT("dentro:%s@%.0f/%.0f"), *Short(InsideCar), Progress, ConflictEndCm));
                break;
            }
        }

        // 2) Vehiculos que se acercan por otras entradas y a los que debo ceder.
        for (int32 e = 0; !bBlocked && e < EntryLanes.Num(); ++e)
        {
            ASplineRoad* Other = EntryLanes[e];
            if (!Other || Other == Entry || !Other->Spline)
            {
                continue;
            }
            const int32 OtherRank = RuleRank(Other);
            if (OtherRank < MyRank)
            {
                continue; // ellos me ceden a mi
            }

            Cars.Reset();
            if (Registry)
            {
                Cars = Registry->GetCarsOnLane(Other);
            }
            const float OtherLen = Other->Spline->GetSplineLength();
            const float OtherVMaxCms = Other->GetSpeedLimitAtDistance(OtherLen) / 0.036f;

            for (ATrafficCar* C : Cars)
            {
                if (!C || C == Car || !C->IsPoolActive())
                {
                    continue;
                }
                // Llegada suponiendo que puede acelerar en cualquier momento hasta el limite del carril (o su velocidad
                // si va mas rapido). Con distancia / velocidad actual un coche parado en la linea "tardaba" una
                // eternidad y se le podia cruzar justo delante.
                const float DistToEnd = FMath::Max(0.f, OtherLen - C->GetCachedDistanceAlongSpline(Other->Spline));
                const float V = FMath::Max(0.f, C->GetForwardSpeedMs() * 100.f);
                const float VMax = FMath::Max(V, OtherVMaxCms);
                const float A = PriorityArrivalAccelCmps2;
                const float TAcc = (VMax - V) / A;
                const float DAcc = V * TAcc + 0.5f * A * TAcc * TAcc;
                auto ArrivalSec = [&](float D)
                {
                    return D <= DAcc ? (FMath::Sqrt(V * V + 2.f * A * D) - V) / A : TAcc + (D - DAcc) / FMath::Max(100.f, VMax);
                };
                if (ArrivalSec(DistToEnd) > GapNeeded)
                {
                    continue; // ni siquiera llega a su linea dentro del hueco
                }

                // Recorrido del otro: el registrado; si aun no se ha registrado, el que ya ha decidido (se decide al entrar
                // en el acceso); y solo si no hay ninguno, cualquiera posible.
                const FIntersectionVehicleState* OS = FindStateConst(C);
                if (OS && OS->ExitLane.IsValid())
                {
                    OtherExits.Reset();
                    OtherExits.Add(OS->ExitLane.Get());
                }
                else if (C->DesiredExitRoad && C->SplineActor == Other)
                {
                    OtherExits.Reset();
                    OtherExits.Add(C->DesiredExitRoad);
                }
                else
                {
                    ExitsOf(Other, OtherExits);
                }

                // El hueco se mide hasta donde su recorrido se cruza con el mio (como el hueco critico de HCM, que es el
                // intervalo entre coches de la principal en el punto de conflicto). Antes era hasta su linea y, sumado a
                // esperar a que el anterior saliera de la zona de conflicto, el hueco exigido era de 8-9 s: la secundaria
                // casi nunca podia girar a la izquierda.
                bool bConflict = false;
                EIntersectionTurnType OtherTurn = EIntersectionTurnType::Unknown;
                float BestEta = BIG_NUMBER;
                for (const ASplineRoad* OE : OtherExits)
                {
                    float ArcStart = 0.f, ArcEnd = 0.f;
                    if (GetConflictZoneOnB(Entry, Exit, Other, OE, ArcStart, ArcEnd))
                    {
                        const float Eta = ArrivalSec(DistToEnd + ArcStart);
                        if (Eta < BestEta)
                        {
                            BestEta = Eta;
                            OtherTurn = RouteTurn(Other, OE);
                        }
                        bConflict = true;
                    }
                }
                if (!bConflict || BestEta > GapNeeded)
                {
                    continue;
                }

                bool bMustYield = OtherRank > MyRank;
                if (!bMustYield)
                {
                    // Mismo rango. Via con prioridad: el que gira a la izquierda cede al que va
                    // recto o gira a la derecha. Entre accesos que ceden: prioridad a la derecha.
                    if (MyRank >= 2)
                    {
                        bMustYield = (MyTurn == EIntersectionTurnType::Left && OtherTurn != EIntersectionTurnType::Left);
                    }
                    else
                    {
                        const FVector MyDir = Entry->Spline->GetDirectionAtDistanceAlongSpline(Entry->Spline->GetSplineLength(), ESplineCoordinateSpace::World).GetSafeNormal2D();
                        const FVector OtherDir = Other->Spline->GetDirectionAtDistanceAlongSpline(OtherLen, ESplineCoordinateSpace::World).GetSafeNormal2D();
                        const FVector MyRight = FVector::CrossProduct(FVector::UpVector, MyDir);
                        bMustYield = FVector::DotProduct(OtherDir, -MyRight) > 0.7f;
                    }
                }

                if (bMustYield)
                {
                    bBlocked = true;
                    SignedBlockReason.Add(Car, FString::Printf(TEXT("cede:%s@%.1f/%.1f"), *Short(C), BestEta, GapNeeded));
                    break;
                }
            }
        }

        if (!bBlocked)
        {
            S.bGranted = true;
            SignedGranted.Add(Car);
        }
    }

    // Momento de cada concesion (se conserva mientras siga concedido).
    for (auto It = SignedGrantTime.CreateIterator(); It; ++It)
    {
        if (!SignedGranted.Contains(It.Key()))
        {
            It.RemoveCurrent();
        }
    }
    for (const TWeakObjectPtr<const ATrafficCar>& G : SignedGranted)
    {
        if (!SignedGrantTime.Contains(G))
        {
            SignedGrantTime.Add(G, World->GetTimeSeconds());
        }
    }
}
