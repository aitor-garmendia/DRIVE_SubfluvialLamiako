#include "Components/TrafficRoundaboutController.h"
#include "Objects/TrafficLog.h"

#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/VehicleListComponent.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Components/SplineComponent.h"
#include "DrawDebugHelpers.h"
#include "EngineUtils.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "HAL/IConsoleManager.h"

CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);

static TAutoConsoleVariable<int32> CVarRbxLogSlow(
	TEXT("traffic.Glorieta.RegistroLentos"), 0,
	TEXT("1: cada 5 s, una linea GLORIETA_LENTO por coche que va a 1,8-12 km/h en un anillo, con el tope de velocidad que manda."));

namespace
{
	/** Dos carriles del mismo acceso (paralelos, hasta dos carriles de distancia). */
	bool IsSameArm(const ASplineRoad* A, const ASplineRoad* B)
	{
		if (!A || !B || A == B)
		{
			return A == B;
		}
		for (const ASplineRoad* X : { (const ASplineRoad*)A->LeftParallel, (const ASplineRoad*)A->RightParallel })
		{
			if (X == B || (X && (X->LeftParallel == B || X->RightParallel == B)))
			{
				return true;
			}
		}
		return B->LeftParallel == A || B->RightParallel == A;
	}

	/** Nombre legible para el diagnostico (etiqueta en el editor). */
	FString Nm(const AActor* A)
	{
#if WITH_EDITOR
		return A ? A->GetActorLabel() : TEXT("-");
#else
		return GetNameSafe(A);
#endif
	}
}

ATrafficRoundaboutController::ATrafficRoundaboutController()
{
	PrimaryActorTick.bCanEverTick = true;
}

void ATrafficRoundaboutController::BeginPlay()
{
	Super::BeginPlay();

	if (RingLane && RingLane->VehicleList)
	{
		RingLane->VehicleList->bLoopLane = true;
	}

	if (bAutoComputeSOnBeginPlay)
	{
		AutoComputeEntryExitSFromSplinePoints();
	}

	if (OuterRing)
	{
		OuterRing->InnerRings.AddUnique(this);
	}
	FixStopLines();
	StatsNextLogSec = StatsLogIntervalSec;
}

void ATrafficRoundaboutController::FixStopLines()
{
	TArray<const USplineComponent*> Rings;
	if (RingLane && RingLane->Spline) { Rings.Add(RingLane->Spline); }
	for (const ATrafficRoundaboutController* Y : YieldToRings)
	{
		if (Y && Y->RingLane && Y->RingLane->Spline) { Rings.AddUnique(Y->RingLane->Spline); }
	}
	for (const FRoundaboutEntry& E : Entries)
	{
		ASplineRoad* A = E.ApproachLane;
		if (!A || !A->Spline || Rings.IsEmpty()) { continue; }
		const float Len = A->Spline->GetSplineLength();
		float Need = 0.f;
		for (float D = 0.f; D <= FMath::Min(Len, 4000.f); D += 50.f)
		{
			const FVector P = A->Spline->GetLocationAtDistanceAlongSpline(Len - D, ESplineCoordinateSpace::World);
			double Best = BIG_NUMBER;
			for (const USplineComponent* Ring : Rings)
			{
				Best = FMath::Min(Best, FVector::Dist2D(P, Ring->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World)));
			}
			// Medio carril y medio coche.
			if (Best < 260.0) { Need = D; }
			else if (Best > 900.0) { break; }
		}
		A->RoundaboutStopLineDistanceCm = FMath::Min(FMath::Max(A->RoundaboutStopLineDistanceCm, Need), FMath::Max(300.f, Len - 250.f));
		A->RoundaboutDecisionStartCm = FMath::Max(A->RoundaboutDecisionStartCm, A->RoundaboutStopLineDistanceCm + 3000.f);
		EntryGrantMaxDistanceCm = FMath::Max(EntryGrantMaxDistanceCm, A->RoundaboutStopLineDistanceCm + 350.f);
	}
}

const FVector4& ATrafficRoundaboutController::GetCrossing(const ASplineRoad* Approach, const ATrafficRoundaboutController* Ring) const
{
	const TPair<TWeakObjectPtr<const ASplineRoad>, TWeakObjectPtr<const ATrafficRoundaboutController>> Key(Approach, Ring);
	if (const FVector4* Found = Crossings.Find(Key))
	{
		return *Found;
	}
	const USplineComponent* S = Approach->Spline;
	const USplineComponent* RingS = Ring->RingLane->Spline;
	const float Len = S->GetSplineLength();
	FVector4 Best(S->GetLocationAtDistanceAlongSpline(Len, ESplineCoordinateSpace::World), 0.0);
	double BestD = BIG_NUMBER;
	for (float D = 0.f; D <= FMath::Min(Len, 4000.f); D += 50.f)
	{
		const FVector P = S->GetLocationAtDistanceAlongSpline(Len - D, ESplineCoordinateSpace::World);
		const double Dist = FVector::Dist2D(P, RingS->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World));
		if (Dist < BestD)
		{
			BestD = Dist;
			Best = FVector4(P, D);
		}
	}
	return Crossings.Add(Key, Best);
}

float ATrafficRoundaboutController::GetExitWeight(const ASplineRoad* ExitLane) const
{
	for (const FRoundaboutExit& Exit : Exits)
	{
		if (Exit.ExitLane == ExitLane)
		{
			return FMath::Max(0.f, Exit.Weight);
		}
	}
	return 1.f;
}

void ATrafficRoundaboutController::Tick(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, RoundaboutControllers);
	Super::Tick(DeltaTime);
	Evaluate();
	if (!OuterRing && GetWorld() && GetWorld()->GetTimeSeconds() >= RbxStuckNextCheckSec)
	{
		RbxStuckNextCheckSec = GetWorld()->GetTimeSeconds() + 5.f;
		RbxCheckStuck();
	}
	if (!OuterRing && StatsLogIntervalSec > 0.f && GetWorld() && GetWorld()->GetTimeSeconds() >= StatsNextLogSec)
	{
		StatsNextLogSec = GetWorld()->GetTimeSeconds() + StatsLogIntervalSec;
		int32 OnRing = RingLane && RingLane->VehicleList ? RingLane->VehicleList->GetVehicleCount() : 0;
		for (const ATrafficRoundaboutController* In : InnerRings)
		{
			OnRing += In && In->RingLane && In->RingLane->VehicleList ? In->RingLane->VehicleList->GetVehicleCount() : 0;
		}
#if WITH_EDITOR
		const FString Name = GetActorLabel();
#else
		const FString Name = GetName();
#endif
		UE_LOG(LogTemp, Display,
			TEXT("GLORIETA %s t=%.0f entradas=%d salidas=%d en_anillo=%d pasos_al_exterior=%d planes=%d llegadas_con_plan=%d carril_previsto=%d salida_prevista=%d cortesias=%d traspasos_cedidos=%d"),
			*Name, GetWorld()->GetTimeSeconds(), StatEntered, StatExited, OnRing, StatTransfers, StatPlans,
			StatPlanArrivals, StatPlanLaneOk, StatPlanExitKept, StatCourtesy, StatCededTransfers);
		// Coches en el anillo: carril, salida buscada, velocidad y coches en esa salida (para ver atascos).
		for (TActorIterator<ATrafficCar> It(GetWorld()); It; ++It)
		{
			const ATrafficCar* C = *It;
			const ASplineRoad* L = C ? C->SplineActor : nullptr;
			if (!L || !L->bIsRoundaboutRing || !L->RoundaboutController || L->RoundaboutController->GetOuterController() != this)
			{
				continue;
			}
			const ASplineRoad* X = C->DesiredRoundaboutExitRoad;
#if WITH_EDITOR
			const FString XName = X ? X->GetActorLabel() : TEXT("-");
#else
			const FString XName = GetNameSafe(X);
#endif
			UE_LOG(LogTemp, Display, TEXT("GLORIETA %s   coche=%s anillo=%d salida=%s kmh=%.1f estado=%d coches_en_salida=%d"),
				*Name, *C->GetName(), L->RoundaboutController->GetRingLevel(), *XName, C->GetForwardSpeedKmh(),
				(int32)C->RoundaboutDriveState, X && X->VehicleList ? X->VehicleList->GetVehicleCount() : -1);
		}
	}
	if (bDebugRoundabout && RingLane && RingLane->Spline && GetWorld())
	{
		DebugDrawEntryExitPoints();
		for (const FRoundaboutEntry& Entry : Entries)
		{
			const FVector P = RingLane->Spline->GetLocationAtDistanceAlongSpline(
				Entry.EntrySOnRing,
				ESplineCoordinateSpace::World
			);

			DrawDebugSphere(GetWorld(), P + FVector(0,0,80), 45.f, 12, FColor::Green, false, 0.f);
			DrawDebugString(GetWorld(), P + FVector(0,0,150),
				FString::Printf(TEXT("ENTRY %s %.0f"), *GetNameSafe(Entry.ApproachLane), Entry.EntrySOnRing),
				nullptr, FColor::Green, 0.f, true);
		}

		for (const FRoundaboutExit& Exit : Exits)
		{
			const FVector P = RingLane->Spline->GetLocationAtDistanceAlongSpline(
				Exit.ExitSOnRing,
				ESplineCoordinateSpace::World
			);

			DrawDebugSphere(GetWorld(), P + FVector(0,0,80), 45.f, 12, FColor::Red, false, 0.f);
			DrawDebugString(GetWorld(), P + FVector(0,0,150),
				FString::Printf(TEXT("EXIT %s %.0f"), *GetNameSafe(Exit.ExitLane), Exit.ExitSOnRing),
				nullptr, FColor::Red, 0.f, true);
		}
	}
}

void ATrafficRoundaboutController::RbxCheckStuck()
{
	const float Now = GetWorld()->GetTimeSeconds();
	const bool bLogSlowRingCars = CVarRbxLogSlow.GetValueOnGameThread() != 0;
	TSet<TWeakObjectPtr<const ATrafficCar>> Seen;
	for (TActorIterator<ATrafficCar> It(GetWorld()); It; ++It)
	{
		const ATrafficCar* C = *It;
		const ASplineRoad* L = C && C->IsPoolActive() ? C->SplineActor : nullptr;
		if (!L || !L->bIsRoundaboutRing || !L->RoundaboutController || L->RoundaboutController->GetOuterController() != this)
		{
			continue;
		}
		// Lentos (1,8 a 12 km/h) en el anillo: GLORIETA_LENTO en cada pasada (cada 5 s), con el tope que manda.
		const float V = C->GetForwardSpeedCmps();
		if (V > 50.f)
		{
			if (bLogSlowRingCars && V < 333.f)
			{
				C->RbxLogStuck(0.f, true);
			}
			continue;
		}
		Seen.Add(C);
		FVector2f& S = RbxStopped.FindOrAdd(C, FVector2f(Now, Now + 20.f));
		if (Now >= S.Y)
		{
			S.Y = Now + 30.f;
			C->RbxLogStuck(Now - S.X);
		}
	}
	for (auto It = RbxStopped.CreateIterator(); It; ++It)
	{
		if (!Seen.Contains(It.Key()))
		{
			It.RemoveCurrent();
		}
	}
}

void ATrafficRoundaboutController::RegisterApproachingVehicle(
	ATrafficCar* Car,
	ASplineRoad* Approach,
	ASplineRoad* DesiredExit)
{
	if (!Car || !Approach || !DesiredExit || !GetWorld())
	{
		return;
	}

	FRoundaboutRequest* Existing = FindRequest(Car);
	const float Now = GetWorld()->GetTimeSeconds();

	if (!Existing)
	{
		FRoundaboutRequest NewReq;
		NewReq.Car = Car;
		NewReq.ApproachLane = Approach;
		NewReq.DesiredExitLane = DesiredExit;
		NewReq.RequestTime = Now;
		NewReq.LastSeenTime = Now;
		NewReq.bGranted = false;
		Requests.Add(NewReq);
	}
	else
	{
		Existing->ApproachLane = Approach;
		Existing->DesiredExitLane = DesiredExit;
		Existing->LastSeenTime = Now;
	}
}

bool ATrafficRoundaboutController::HasEnterPermission(const ATrafficCar* Car) const
{
	const FRoundaboutRequest* Req = FindRequestConst(Car);
	return Req && Req->bGranted;
}

bool ATrafficRoundaboutController::ShouldVehicleStop(const ATrafficCar* Car) const
{
	if (!Car)
	{
		return false;
	}

	if (HasEnterPermission(Car))
	{
		return false;
	}

	// Cualquier coche del acceso sin permiso frena hacia la linea (antes solo el primero: los de detras seguian
	// al de delante y, cuando este entraba, cruzaban la linea sin permiso y sin tiempo de frenar).
	return true;
}

float ATrafficRoundaboutController::GetEntrySForApproach(const ASplineRoad* Approach) const
{
	for (const FRoundaboutEntry& Entry : Entries)
	{
		if (Entry.ApproachLane == Approach)
		{
			return Entry.EntrySOnRing;
		}
	}

	return -1.f;
}

float ATrafficRoundaboutController::GetExitSForExitLane(const ASplineRoad* ExitLane) const
{
	for (const FRoundaboutExit& Exit : Exits)
	{
		if (Exit.ExitLane == ExitLane)
		{
			return Exit.ExitSOnRing;
		}
	}

	return -1.f;
}

bool ATrafficRoundaboutController::CanEnterAtS(float EntryS, const ATrafficCar* Candidate, float GapScale) const
{
	if (!RingLane || !RingLane->Spline || !RingLane->VehicleList)
	{
		return false;
	}

	const float Len = RingLane->Spline->GetSplineLength();
	if (Len <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	auto NormalizeS = [Len](float S)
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
	};

	auto ForwardDelta = [Len, NormalizeS](float FromS, float ToS)
	{
		float D = NormalizeS(ToS) - NormalizeS(FromS);

		if (D < 0.f)
		{
			D += Len;
		}

		return D;
	};

	EntryS = NormalizeS(EntryS);

	// Entradas nuevas (no al revisar un permiso ya concedido): no llenar el anillo por encima de su capacidad.
	if (GapScale >= 1.f)
	{
		if (UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this))
		{
			// Coches en el anillo mas los que ya tienen permiso y aun no han entrado (si no, con las tres entradas
			// concediendo a la vez desde 15 m antes, el limite se sobrepasaba).
			int32 InRing = Registry->GetCarsOnLane(RingLane).Num();
			for (const FRoundaboutRequest& R : Requests)
			{
				if (R.bGranted && R.Car.IsValid() && R.Car.Get() != Candidate && R.Car->SplineActor != RingLane)
				{
					++InRing;
				}
			}
			const int32 MaxCars = MaxRingOccupancy > 0 ? MaxRingOccupancy : FMath::Max(3, FMath::FloorToInt(Len / FMath::Max(500.f, RingSpacingPerCarCm)));
			if (InRing >= MaxCars)
			{
				return false;
			}
		}
	}

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	RingLane->VehicleList->GetNeighborsByDistance(EntryS, Pred, Succ);

	const float CandidateSpeedCmps =
		Candidate
		? FMath::Max(80.f, Candidate->GetForwardSpeedMs() * 100.f)
		: 80.f;

	const float CandidateHalfLen =
		Candidate
		? Candidate->GetHalfVehicleLengthCm()
		: 225.f;

	const float PhysicalBufferCm = CandidateHalfLen + 220.f;

	// Coche que irá delante del candidato dentro del anillo.
	if (Succ)
	{
		float RearS = 0.f;
		float FrontS = 0.f;

		if (RingLane->VehicleList->GetVehicleBounds(Succ, RearS, FrontS))
		{
			RearS = NormalizeS(RearS);
			FrontS = NormalizeS(FrontS);

			const float FrontGap = ForwardDelta(EntryS, RearS);

			const ATrafficCar* FrontCar = Cast<ATrafficCar>(Succ);
			const float FrontSpeedCmps =
				FrontCar
				? FMath::Max(0.f, FrontCar->GetForwardSpeedMs() * 100.f)
				: 0.f;

			const float ClosingCmps = FMath::Max(0.f, CandidateSpeedCmps - FrontSpeedCmps);

			const float RequiredFrontGap = FMath::Max(
				MinEntryGapFrontCm,
				PhysicalBufferCm
				+ CandidateSpeedCmps * MinEntryTimeGapFrontSec
				+ ClosingCmps * 0.65f
			);

			if (FrontGap < RequiredFrontGap)
			{
				return false;
			}

			// "No entres si no puedes salir": el coche del anillo justo por delante de la entrada esta parado.
			if (GapScale >= 1.f && FrontSpeedCmps < 100.f && FrontGap < 2500.f)
			{
				return false;
			}
		}
	}

	// Coche que viene por detrás en el anillo.
	if (Pred)
	{
		float RearS = 0.f;
		float FrontS = 0.f;

		if (RingLane->VehicleList->GetVehicleBounds(Pred, RearS, FrontS))
		{
			RearS = NormalizeS(RearS);
			FrontS = NormalizeS(FrontS);

			const float BackGap = ForwardDelta(FrontS, EntryS);

			const ATrafficCar* BackCar = Cast<ATrafficCar>(Pred);

			// Espera mutua: el coche del anillo esta parado precisamente por el candidato (su sensor frontal lo
			// ve en la boca de la glorieta). Dejarle entrar es lo que deshace el bloqueo.
			if (BackCar && Candidate && BackCar->SensorBlocker == Candidate && BackCar->GetForwardSpeedMs() < 1.5f)
			{
				return true;
			}
			const float BackSpeedCmps =
				BackCar
				? FMath::Max(80.f, BackCar->GetForwardSpeedMs() * 100.f)
				: 80.f;

			const float ClosingCmps = FMath::Max(0.f, BackSpeedCmps - CandidateSpeedCmps);

			const float RequiredBackGap = FMath::Max(
				MinEntryGapBackCm,
				PhysicalBufferCm
				+ BackSpeedCmps * MinEntryTimeGapBackSec
				+ ClosingCmps * 0.85f
			);

			if (BackGap < RequiredBackGap * FMath::Max(0.5f, GapScale))
			{
				return false;
			}

			// Hueco critico en tiempo: lo que tarda el coche del anillo en llegar a la entrada, frente al critico mas
			// lo que tarda el candidato en llegar a la linea (el permiso se decide antes de llegar).
			const float BackSpeedRealCmps = BackCar ? FMath::Max(0.f, BackCar->GetForwardSpeedMs() * 100.f) : 0.f;
			float CandidateEtaSec = 0.f;
			if (Candidate && Candidate->SplineActor && Candidate->SplineActor->bIsRoundaboutApproach)
			{
				const float ToLineCm = FMath::Max(0.f, GetDistanceToEnd(Candidate, Candidate->SplineActor)
					- Candidate->SplineActor->RoundaboutStopLineDistanceCm - Candidate->VehicleLengthCm * 0.5f);
				CandidateEtaSec = ToLineCm / FMath::Max(300.f, Candidate->GetForwardSpeedMs() * 100.f);
			}
			if (BackSpeedRealCmps > 150.f && BackGap / BackSpeedRealCmps < (EntryCriticalGapSec * (Candidate ? FMath::Clamp(Candidate->GetDriverGapFactor(), 0.7f, 1.4f) : 1.f) + CandidateEtaSec) * GapScale)
			{
				return false;
			}
		}
	}

	return true;
}

void ATrafficRoundaboutController::Evaluate()
{
	// Aceptacion de huecos por conductor (como en microsimulacion): sin reservas de zonas ni limites de ocupacion.
	// El anillo tiene prioridad absoluta; cada coche que llega decide con su hueco critico o de seguimiento.
	Cleanup();
	CleanupReservations();

	if (!GetWorld())
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();

	auto Ungrant = [](FRoundaboutRequest& Req)
	{
		Req.bGranted = false;
		Req.GrantedTime = -BIG_NUMBER;
		Req.GrantedEntryS = -1.f;
	};

	for (FRoundaboutRequest& Req : Requests)
	{
		if (!Req.Car.IsValid() || !Req.ApproachLane.IsValid() || !Req.DesiredExitLane.IsValid())
		{
			Ungrant(Req);
			continue;
		}

		// Decide el primero de cada cola y, en peloton, el que va justo detras de uno que ya tiene permiso: entra en el
		// mismo hueco si le cabe (con su propio tiempo hasta la linea). Antes el segundo no se evaluaba hasta que el
		// primero ya estaba en el anillo y mientras tanto frenaba hacia la linea: entradas cada 3,5-4 s como minimo.
		if (GetHeadVehicleForApproach(Req.ApproachLane.Get()) != Req.Car.Get())
		{
			const ASplineRoad* PlatoonLane = Req.ApproachLane.Get();
			const ATrafficCar* Ahead = PlatoonLane->VehicleList
				? Cast<ATrafficCar>(PlatoonLane->VehicleList->GetLeader(Req.Car.Get()))
				: nullptr;
			if (!Ahead || !HasEnterPermission(Ahead))
			{
				const ATrafficCar* Head = GetHeadVehicleForApproach(Req.ApproachLane.Get());
				Req.DenyWhy = FString::Printf(TEXT("no es el primero de su acceso (primero=%s, delante=%s sin permiso)"),
					*GetNameSafe(Head), *GetNameSafe(Ahead));
				Ungrant(Req);
				continue;
			}
		}

		const float EntryS = GetEntrySForApproach(Req.ApproachLane.Get());
		if (EntryS < 0.f)
		{
			Req.DenyWhy = TEXT("su acceso no tiene entrada en este anillo");
			Ungrant(Req);
			continue;
		}

		// Comprometido: ya no puede parar antes de la linea (o la ha pasado): entra.
		if (Req.bGranted && IsPastEntryLine(Req, true))
		{
			Req.GrantedEntryS = EntryS;
			continue;
		}
		// En la boca sin permiso (se paso la linea de verdad, con el morro metido en el anillo): tiene que despejar.
		// Antes bastaba con estar a menos de 50 cm de la linea, que es justo donde se detiene cualquier coche que
		// para en el ceda: todos entraban sin mirar el anillo (35 de 81 entradas con el del anillo a 1-4 m).
		const ATrafficCar* ReqCar = Req.Car.Get();
		const float FrontToLineCm = GetDistanceToEnd(ReqCar, Req.ApproachLane.Get()) - ReqCar->VehicleLengthCm * 0.5f
			- Req.ApproachLane->RoundaboutStopLineDistanceCm;
		if (FrontToLineCm < -150.f)
		{
			Req.bGranted = true;
			Req.GrantedTime = Now;
			Req.GrantedEntryS = EntryS;
			continue;
		}

		if (!IsRequestCloseEnoughToEntry(Req))
		{
			Req.DenyWhy = FString::Printf(TEXT("lejos de la linea (%.0f m al final)"), GetDistanceToEnd(ReqCar, Req.ApproachLane.Get()) / 100.f);
			Ungrant(Req);
			continue;
		}

		// Histeresis: con el permiso ya dado solo se retira si el hueco cae claramente (60 %).
		LastWhy.Reset();
		const bool bAccept = AcceptsGap(Req, EntryS, Req.bGranted ? 0.6f : 1.f);
		if (!bAccept)
		{
			Req.DenyWhy = LastWhy.IsEmpty() ? TEXT("hueco (sin detalle)") : LastWhy;
		}
		if (bAccept && !Req.bGranted)
		{
			Req.bGranted = true;
			Req.GrantedTime = Now;
			Req.GrantedEntryS = EntryS;
		}
		else if (!bAccept && Req.bGranted)
		{
			Ungrant(Req);
		}
	}

	// Diagnostico: quien lleva mas de 30 s esperando y por que (cada 10 s). Buscar GLORIETA_ESPERA en el registro.
	for (FRoundaboutRequest& Req : Requests)
	{
		if (!Req.bGranted && Req.Car.IsValid() && Now - Req.RequestTime > 30.f && Now - Req.DenyLogTime > 10.f)
		{
			Req.DenyLogTime = Now;
			UE_LOG(LogTemp, Display, TEXT("GLORIETA_ESPERA %s coche=%s acceso=%s espera=%.0f s motivo: %s"), *Nm(this),
				*GetNameSafe(Req.Car.Get()), *Nm(Req.ApproachLane.Get()), Now - Req.RequestTime, *Req.DenyWhy);
		}
	}
}

bool ATrafficRoundaboutController::AcceptsGap(const FRoundaboutRequest& Req, float EntryS, float GapScale) const
{
	const ATrafficCar* Candidate = Req.Car.Get();
	const ASplineRoad* Approach = Req.ApproachLane.Get();
	if (!Candidate || !Approach || !RingLane || !RingLane->Spline || !RingLane->VehicleList || !GetWorld())
	{
		return false;
	}
	const float Len = RingLane->Spline->GetSplineLength();
	if (Len <= KINDA_SMALL_NUMBER)
	{
		return false;
	}
	EntryS = NormalizeRingS(EntryS);

	// 2) Hueco critico (variacion por conductor). Lo necesitan todos los que entran, tambien el segundo de un peloton
	//    (teoria de aceptacion de huecos: en un hueco t entran 1 + (t - tc) / tf coches, cada uno con al menos tc de
	//    margen hasta el siguiente del anillo). Antes el segundo entraba con solo tf (2,6 s): coches metiendose a
	//    4-6 m de uno del anillo, frenazos y el anillo acababa en cola.
	//    El tiempo de seguimiento tf (intervalo entre dos entradas seguidas del mismo acceso) no se impone: sale del
	//    avance de la cola (seguimiento IDM). Imponerlo hacia frenar al segundo hasta casi pararse en la linea y
	//    las entradas salian cada 6 s como minimo (capacidad de cada acceso a la mitad).
	const float DriverFactor = FMath::Clamp(Candidate->GetDriverGapFactor(), 0.7f, 1.4f);
	const float WaitSec = GetWorld()->GetTimeSeconds() - Req.RequestTime;
	const float Patience = FMath::Lerp(1.f, 0.6f, FMath::Clamp((WaitSec - 12.f) / 20.f, 0.f, 1.f));
	const float RequiredSec = EntryCriticalGapSec * DriverFactor * GapScale * Patience;

	// Lo que tarda el candidato en llegar a la linea.
	const float ToLineCm = FMath::Max(0.f, GetDistanceToEnd(Candidate, Approach) - Candidate->VehicleLengthCm * 0.5f
		- Approach->RoundaboutStopLineDistanceCm);
	const float CandidateEtaSec = ToLineCm / FMath::Max(300.f, Candidate->GetForwardSpeedMs() * 100.f);

	// Desde la linea hasta cada anillo hay camino: un coche del anillo que llegue mientras tanto tambien cuenta.
	const auto EtaAt = [&](double FromEndCm)
	{
		return CandidateEtaSec + FMath::Max(0.f, Approach->RoundaboutStopLineDistanceCm - (float)FromEndCm - 500.f) / 550.f;
	};
	if (!GapOnRing(Candidate, Approach, EntryS, EtaAt(0.0), RequiredSec))
	{
		LastWhy = FString::Printf(TEXT("hueco en su anillo %s (pide %.1f s): %s"), *Nm(RingLane), RequiredSec, *LastWhy);
		return false;
	}
	// Otro con permiso anterior que va a pasar por donde yo voy a pasar (otro acceso u otro carril del mismo acceso).
	{
		TArray<FVector, TInlineAllocator<4>> Mine;
		GetPathPoints(Approach, Mine);
		if (HasGrantedConflict(Candidate, Approach, Mine, 1200.f, Req.bGranted ? Req.GrantedTime : BIG_NUMBER))
		{
			LastWhy = TEXT("su recorrido cruza el de otro con permiso: ") + LastWhy;
			return false;
		}
	}
	// Los de dentro que van a salir se pasan al exterior poco antes de su salida: cuentan como si ya fuesen por el.
	{
		const ATrafficRoundaboutController* Outer = GetOuterController();
		if (Outer->RingLane && Outer->RingLane->Spline)
		{
			const FVector4& X = GetCrossing(Approach, Outer);
			const USplineComponent* OS = Outer->RingLane->Spline;
			const float S = OS->GetDistanceAlongSplineAtSplineInputKey(OS->FindInputKeyClosestToWorldLocation(FVector(X.X, X.Y, X.Z)));
			if (!Outer->InnerCarsClear(S, EtaAt(X.W), RequiredSec))
			{
				LastWhy = TEXT("coche de un anillo interior que va a pasarse al exterior para salir: ") + Outer->LastWhy;
				return false;
			}
		}
	}
	// Glorieta de varios carriles: quien entra al carril interior cruza los exteriores y necesita hueco tambien ahi.
	if (YieldToRings.Num() > 0)
	{
		for (const ATrafficRoundaboutController* Y : YieldToRings)
		{
			if (!Y || Y == this || !Y->RingLane || !Y->RingLane->Spline)
			{
				continue;
			}
			// Donde el acceso corta ese anillo, no donde acaba.
			const FVector4& X = GetCrossing(Approach, Y);
			// Con el hueco completo: con el 75 % los que iban al anillo interior se cruzaban con los del exterior.
			if (!Y->AcceptsGapAt(Candidate, FVector(X.X, X.Y, X.Z), EtaAt(X.W), RequiredSec))
			{
				LastWhy = FString::Printf(TEXT("hueco en el anillo que cruza %s (pide %.1f s, llega en %.1f s): %s"), *Nm(Y->RingLane),
					RequiredSec, EtaAt(X.W), *Y->LastWhy);
				return false;
			}
		}
	}
	return true;
}

void ATrafficRoundaboutController::GetPathPoints(const ASplineRoad* Approach, TArray<FVector, TInlineAllocator<4>>& Out) const
{
	Out.Reset();
	if (!Approach || !Approach->Spline)
	{
		return;
	}
	for (const ATrafficRoundaboutController* Y : YieldToRings)
	{
		if (Y && Y != this && Y->RingLane && Y->RingLane->Spline)
		{
			const FVector4& X = GetCrossing(Approach, Y);
			Out.Add(FVector(X.X, X.Y, X.Z));
		}
	}
	Out.Add(Approach->Spline->GetLocationAtDistanceAlongSpline(Approach->Spline->GetSplineLength(), ESplineCoordinateSpace::World));
}

bool ATrafficRoundaboutController::HasGrantedConflict(const ATrafficCar* Candidate, const ASplineRoad* Approach,
	const TArray<FVector, TInlineAllocator<4>>& Points, float RadiusCm, float MyGrantTime) const
{
	const UWorld* W = GetWorld();
	if (!W || Points.Num() == 0)
	{
		return false;
	}
	const float Now = W->GetTimeSeconds();
	const ATrafficRoundaboutController* Outer = GetOuterController();
	TArray<const ATrafficRoundaboutController*, TInlineAllocator<4>> Group;
	Group.Add(Outer);
	for (const ATrafficRoundaboutController* In : Outer->InnerRings)
	{
		if (In) { Group.AddUnique(In); }
	}
	TArray<FVector, TInlineAllocator<4>> Other;
	for (const ATrafficRoundaboutController* C : Group)
	{
		for (const FRoundaboutRequest& R : C->Requests)
		{
			const ATrafficCar* O = R.Car.Get();
			const ASplineRoad* A = R.ApproachLane.Get();
			// Solo los que tienen el permiso desde antes que yo; los de mi mismo acceso van delante en el peloton.
			if (!R.bGranted || !O || O == Candidate || !A || A == Approach || R.GrantedTime >= MyGrantTime)
			{
				continue;
			}
			// Aun por pasar: en su acceso, o recien entrado (cruzando los anillos).
			if (O->SplineActor != A && Now - R.GrantedTime > 3.f)
			{
				continue;
			}
			// Los carriles de un mismo acceso entran en paralelo (el izquierdo a los anillos interiores, el derecho al
			// exterior): no se cruzan. Antes contaban como cruce (recorridos a menos de 12 m) y el carril izquierdo casi
			// nunca entraba: el derecho conseguia permiso mucho mas a menudo (Eje101, 2026-12-05: Eje114I_M9 y
			// Eje104I_M5b con 25-30 coches parados y el anillo casi vacio).
			if (IsSameArm(A, Approach))
			{
				continue;
			}
			// Con permiso pero parado en su acceso desde hace rato (detras de otro, por ejemplo): no va a pasar ya;
			// no bloquea a los demas (se veian esperas por permisos de hace 5-7 s).
			if (O->SplineActor == A && Now - R.GrantedTime > 4.f && O->GetForwardSpeedMs() < 1.f)
			{
				continue;
			}
			C->GetPathPoints(A, Other);
			for (const FVector& P : Points)
			{
				for (const FVector& Q : Other)
				{
					if (FVector::DistSquared2D(P, Q) < FMath::Square(RadiusCm))
					{
						LastWhy = FString::Printf(TEXT("%s desde %s (permiso hace %.1f s)"), *GetNameSafe(O), *Nm(A), Now - R.GrantedTime);
						return true;
					}
				}
			}
		}
	}
	return false;
}

bool ATrafficRoundaboutController::HasPendingEntryNear(const ATrafficCar* Candidate, const FVector& P, float RadiusCm, float MaxEtaSec) const
{
	const ATrafficRoundaboutController* Outer = GetOuterController();
	TArray<const ATrafficRoundaboutController*, TInlineAllocator<4>> Group;
	Group.Add(Outer);
	for (const ATrafficRoundaboutController* In : Outer->InnerRings)
	{
		if (In) { Group.AddUnique(In); }
	}
	TArray<FVector, TInlineAllocator<4>> Path;
	for (const ATrafficRoundaboutController* C : Group)
	{
		for (const FRoundaboutRequest& R : C->Requests)
		{
			const ATrafficCar* O = R.Car.Get();
			const ASplineRoad* A = R.ApproachLane.Get();
			// Solo los que aun estan en su acceso: los que ya han entrado los ve el hueco del anillo.
			if (!R.bGranted || !O || O == Candidate || !A || !A->Spline || O->SplineActor != A)
			{
				continue;
			}
			const float Len = A->Spline->GetSplineLength();
			const float S = A->Spline->GetDistanceAlongSplineAtSplineInputKey(A->Spline->FindInputKeyClosestToWorldLocation(O->GetActorLocation()));
			const float Eta = FMath::Max(0.f, Len - S) / FMath::Max(300.f, O->GetForwardSpeedCmps());
			if (Eta > MaxEtaSec)
			{
				continue;
			}
			C->GetPathPoints(A, Path);
			for (const FVector& Q : Path)
			{
				if (FVector::DistSquared2D(P, Q) < FMath::Square(RadiusCm))
				{
					LastWhy = FString::Printf(TEXT("%s desde %s llega en %.1f s"), *GetNameSafe(O), *Nm(A), Eta);
					return true;
				}
			}
		}
	}
	return false;
}

bool ATrafficRoundaboutController::InnerCarsClear(float EntryS, float CandidateEtaSec, float RequiredSec) const
{
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry || !RingLane || !RingLane->Spline)
	{
		return true;
	}
	const USplineComponent* OS = RingLane->Spline;
	for (const ATrafficRoundaboutController* In : InnerRings)
	{
		if (!In || !In->RingLane)
		{
			continue;
		}
		for (const ATrafficCar* C : Registry->GetCarsOnLane(In->RingLane))
		{
			const float ExitS = IsValid(C) && C->DesiredRoundaboutExitRoad ? GetExitSForExitLane(C->DesiredRoundaboutExitRoad) : -1.f;
			if (ExitS < 0.f)
			{
				continue;
			}
			const float CarS = OS->GetDistanceAlongSplineAtSplineInputKey(OS->FindInputKeyClosestToWorldLocation(C->GetActorLocation()));
			const float ToEntry = ForwardDeltaOnRing(CarS, NormalizeRingS(EntryS));
			const float ToExit = ForwardDeltaOnRing(CarS, NormalizeRingS(ExitS));
			const float V = FMath::Max(0.f, C->GetForwardSpeedMs() * 100.f);
			// Empieza a pasarse como pronto a WinMax de su salida; si sale antes de mi entrada, o le queda lejos, no me afecta.
			const float WinMax = FMath::Max(2500.f, 3.5f * FMath::Max(300.f, V));
			if (ToExit <= ToEntry || ToExit - ToEntry > WinMax)
			{
				continue;
			}
			const float ArrivalSec = ToEntry / FMath::Max(400.f, V);
			if (ToEntry < 600.f || ArrivalSec - CandidateEtaSec < 0.8f * RequiredSec)
			{
				LastWhy = FString::Printf(TEXT("%s en %s a %.0f m, llega en %.1f s"), *GetNameSafe(C), *Nm(In->RingLane), ToEntry / 100.f, ArrivalSec);
				return false;
			}
		}
	}
	return true;
}

bool ATrafficRoundaboutController::AcceptsGapAt(const ATrafficCar* Candidate, const FVector& P, float CandidateEtaSec, float RequiredSec) const
{
	if (!Candidate || !RingLane || !RingLane->Spline || !RingLane->VehicleList)
	{
		return true;
	}
	const float Key = RingLane->Spline->FindInputKeyClosestToWorldLocation(P);
	const float S = RingLane->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
	return GapOnRing(Candidate, nullptr, S, CandidateEtaSec, RequiredSec);
}

bool ATrafficRoundaboutController::GapOnRing(const ATrafficCar* Candidate, const ASplineRoad* Approach, float EntryS,
	float CandidateEtaSec, float RequiredSec) const
{
	if (!Candidate || !RingLane || !RingLane->Spline || !RingLane->VehicleList)
	{
		return false;
	}
	const float Len = RingLane->Spline->GetSplineLength();
	if (Len <= KINDA_SMALL_NUMBER)
	{
		return false;
	}
	EntryS = NormalizeRingS(EntryS);

	// 1) Keep clear: sitio para quedar entero dentro del anillo pasado el punto de conflicto.
	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	RingLane->VehicleList->GetNeighborsByDistance(EntryS, Pred, Succ);
	if (const ATrafficCar* Down = Cast<ATrafficCar>(Succ))
	{
		float RearS = 0.f, FrontS = 0.f;
		if (RingLane->VehicleList->GetVehicleBounds(const_cast<ATrafficCar*>(Down), RearS, FrontS))
		{
			const float Room = ForwardDeltaOnRing(EntryS, NormalizeRingS(RearS));
			const float DownSpeedCmps = FMath::Max(0.f, Down->GetForwardSpeedMs() * 100.f);
			// Sitio para quedar entero dentro con el hueco de atasco (s0 ~3,5 m) por detras del que va delante.
			if (Room < Candidate->VehicleLengthCm + 500.f && DownSpeedCmps < 200.f)
			{
				LastWhy = FString::Printf(TEXT("no cabe: %s parado o lento a %.0f m pasado el punto (%.0f km/h)"), *GetNameSafe(Down), Room / 100.f, DownSpeedCmps * 0.036f);
				return false;
			}
		}
	}

	// 3) Coches del anillo que se acercan al punto de conflicto: el primero que de verdad llega decide
	//    (los que salen antes de mi entrada no cuentan: intermitente). Como mucho 4.
	float QueryS = EntryS;
	AActor* Up = Pred;
	for (int32 i = 0; i < 4 && Up; ++i)
	{
		const ATrafficCar* RingCar = Cast<ATrafficCar>(Up);
		float RearS = 0.f, FrontS = 0.f;
		if (!RingCar || !RingLane->VehicleList->GetVehicleBounds(Up, RearS, FrontS))
		{
			break;
		}
		const float DistToConflict = ForwardDeltaOnRing(NormalizeRingS(FrontS), EntryS);

		// El que acaba de entrar desde este mismo acceso (lider del peloton) va por delante aunque aun este encima del
		// punto de entrada: no es un conflicto (antes le quitaba el permiso al de detras durante medio segundo).
		const TWeakObjectPtr<const ATrafficCar>* LastIn = LastEntryCarByApproach.Find(Approach);
		const bool bMyPlatoonLeader = LastIn && LastIn->Get() == RingCar && DistToConflict > Len - 1500.f;

		// Coche encima del punto de conflicto (morro pasado, cola aun antes): no hay hueco. Antes la distancia salia
		// de casi una vuelta entera y se entraba pegado a el (el del anillo frenaba en seco: onda de parada).
		const float RingCarLenCm = FMath::Max(100.f, ForwardDeltaOnRing(NormalizeRingS(RearS), NormalizeRingS(FrontS)));
		if (!bMyPlatoonLeader && DistToConflict > Len - RingCarLenCm - 100.f)
		{
			LastWhy = FString::Printf(TEXT("%s encima del punto de entrada"), *GetNameSafe(RingCar));
			return false;
		}

		bool bExitsBefore = false;
		if (RingCar->DesiredRoundaboutExitRoad)
		{
			const float ExitS = GetExitSForExitLane(RingCar->DesiredRoundaboutExitRoad);
			if (ExitS >= 0.f)
			{
				const float CarS = NormalizeRingS(0.5f * (RearS + FrontS));
				bExitsBefore = ForwardDeltaOnRing(CarS, NormalizeRingS(ExitS)) < ForwardDeltaOnRing(CarS, EntryS);
			}
		}

		if (!bExitsBefore && !bMyPlatoonLeader)
		{
			// Hueco minimo en espacio: con el coche del anillo parado o muy lento su tiempo de llegada sale enorme y
			// se entraba justo delante de el (anillo cada vez mas lleno y lento hasta bloquearse).
			if (DistToConflict < 700.f)
			{
				LastWhy = FString::Printf(TEXT("%s a %.0f m del punto"), *GetNameSafe(RingCar), DistToConflict / 100.f);
				return false;
			}
			// Llegada del coche del anillo suponiendo que puede acelerar en cualquier momento (~2,5 m/s2 hasta la
			// velocidad de circulacion). Con distancia / velocidad actual, un coche parado o lento "tardaba" una
			// eternidad, se entraba justo delante, frenaba en seco y el anillo acababa en cola y bloqueado.
			const float V = FMath::Max(0.f, RingCar->GetForwardSpeedMs() * 100.f);
			const float VMax = FMath::Max(V, FMath::Max(RingCar->RoundaboutCirculationSpeedKmh, RingCar->RoundaboutEntryMaxSpeedKmh) / 0.036f);
			const float A = 250.f;
			const float TAcc = (VMax - V) / A;
			const float DAcc = V * TAcc + 0.5f * A * TAcc * TAcc;
			const float ArrivalSec = DistToConflict <= DAcc
				? (FMath::Sqrt(V * V + 2.f * A * DistToConflict) - V) / A
				: TAcc + (DistToConflict - DAcc) / FMath::Max(1.f, VMax);
			if (ArrivalSec - CandidateEtaSec < RequiredSec)
			{
				LastWhy = FString::Printf(TEXT("%s a %.0f m llega en %.1f s (%.0f km/h), le quedan %.1f s"), *GetNameSafe(RingCar),
					DistToConflict / 100.f, ArrivalSec, V * 0.036f, ArrivalSec - CandidateEtaSec);
				return false;
			}
			return true;
		}

		// Siguiente coche aguas arriba.
		QueryS = NormalizeRingS(RearS - 1.f);
		AActor* NextPred = nullptr;
		AActor* NextSucc = nullptr;
		RingLane->VehicleList->GetNeighborsByDistance(QueryS, NextPred, NextSucc);
		if (NextPred == Up)
		{
			break;
		}
		Up = NextPred;
	}
	return true;
}

void ATrafficRoundaboutController::Cleanup()
{
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;

	Requests.RemoveAll([Now](const FRoundaboutRequest& Req)
	{
		return !Req.Car.IsValid()
			|| !Req.ApproachLane.IsValid()
			|| !Req.DesiredExitLane.IsValid()
			|| (Now - Req.LastSeenTime) > 2.0f;
	});
}

FRoundaboutRequest* ATrafficRoundaboutController::FindRequest(ATrafficCar* Car)
{
	for (FRoundaboutRequest& Req : Requests)
	{
		if (Req.Car.Get() == Car)
		{
			return &Req;
		}
	}

	return nullptr;
}

const FRoundaboutRequest* ATrafficRoundaboutController::FindRequestConst(const ATrafficCar* Car) const
{
	for (const FRoundaboutRequest& Req : Requests)
	{
		if (Req.Car.Get() == Car)
		{
			return &Req;
		}
	}

	return nullptr;
}

float ATrafficRoundaboutController::GetDistanceToEnd(
	const ATrafficCar* Car,
	const ASplineRoad* Lane) const
{
	if (!Car || !Lane || !Lane->Spline)
	{
		return BIG_NUMBER;
	}

	const float S = Lane->Spline->GetDistanceAlongSplineAtLocation(
		Car->GetActorLocation(),
		ESplineCoordinateSpace::World);

	return FMath::Max(0.f, Lane->Spline->GetSplineLength() - S);
}

ATrafficCar* ATrafficRoundaboutController::GetHeadVehicleForApproach(ASplineRoad* Approach) const
{
	if (!Approach)
	{
		return nullptr;
	}

	ATrafficCar* BestCar = nullptr;
	float BestDistToEnd = BIG_NUMBER;
	float BestRequestTime = BIG_NUMBER;

	for (const FRoundaboutRequest& Req : Requests)
	{
		if (!Req.Car.IsValid() || Req.ApproachLane.Get() != Approach)
		{
			continue;
		}

		const float DistToEnd = GetDistanceToEnd(Req.Car.Get(), Approach);

		if (DistToEnd < BestDistToEnd - 1.f)
		{
			BestDistToEnd = DistToEnd;
			BestRequestTime = Req.RequestTime;
			BestCar = Req.Car.Get();
		}
		else if (FMath::IsNearlyEqual(DistToEnd, BestDistToEnd, 1.f) && Req.RequestTime < BestRequestTime)
		{
			BestRequestTime = Req.RequestTime;
			BestCar = Req.Car.Get();
		}
	}

	return BestCar;
}

bool ATrafficRoundaboutController::IsHeadVehicle(const ATrafficCar* Car) const
{
	const FRoundaboutRequest* Req = FindRequestConst(Car);
	if (!Req || !Req->ApproachLane.IsValid())
	{
		return false;
	}

	return GetHeadVehicleForApproach(Req->ApproachLane.Get()) == Car;
}

void ATrafficRoundaboutController::AutoComputeEntryExitSFromSplinePoints()
{
	if (!RingLane || !RingLane->Spline)
	{
		return;
	}

	for (FRoundaboutEntry& Entry : Entries)
	{
		if (!Entry.ApproachLane || !Entry.ApproachLane->Spline)
		{
			continue;
		}

		const int32 LastPointIndex = Entry.ApproachLane->Spline->GetNumberOfSplinePoints() - 1;

		if (LastPointIndex < 0)
		{
			continue;
		}

		const FVector ApproachEnd =
			Entry.ApproachLane->Spline->GetLocationAtSplinePoint(
				LastPointIndex,
				ESplineCoordinateSpace::World
			);

		const float EntryS =
			RingLane->Spline->GetDistanceAlongSplineAtLocation(
				ApproachEnd,
				ESplineCoordinateSpace::World
			);

		Entry.EntrySOnRing = EntryS;
	}

	for (FRoundaboutExit& Exit : Exits)
	{
		if (!Exit.ExitLane || !Exit.ExitLane->Spline)
		{
			continue;
		}

		const FVector ExitStart =
			Exit.ExitLane->Spline->GetLocationAtSplinePoint(
				0,
				ESplineCoordinateSpace::World
			);

		const float ExitS =
			RingLane->Spline->GetDistanceAlongSplineAtLocation(
				ExitStart,
				ESplineCoordinateSpace::World
			);

		Exit.ExitSOnRing = ExitS;
	}
}

void ATrafficRoundaboutController::DebugDrawEntryExitPoints() const
{
	if (!RingLane || !RingLane->Spline || !GetWorld())
	{
		return;
	}

	for (const FRoundaboutEntry& Entry : Entries)
	{
		const FVector P =
			RingLane->Spline->GetLocationAtDistanceAlongSpline(
				Entry.EntrySOnRing,
				ESplineCoordinateSpace::World
			);

		DrawDebugSphere(GetWorld(), P + FVector(0, 0, 80), 45.f, 12, FColor::Green, false, 0.f);
		DrawDebugString(
			GetWorld(),
			P + FVector(0, 0, 150),
			FString::Printf(TEXT("ENTRY %s %.0f"), *GetNameSafe(Entry.ApproachLane), Entry.EntrySOnRing),
			nullptr,
			FColor::Green,
			0.f,
			true
		);
	}

	for (const FRoundaboutExit& Exit : Exits)
	{
		const FVector P =
			RingLane->Spline->GetLocationAtDistanceAlongSpline(
				Exit.ExitSOnRing,
				ESplineCoordinateSpace::World
			);

		DrawDebugSphere(GetWorld(), P + FVector(0, 0, 80), 45.f, 12, FColor::Red, false, 0.f);
		DrawDebugString(
			GetWorld(),
			P + FVector(0, 0, 150),
			FString::Printf(TEXT("EXIT %s %.0f"), *GetNameSafe(Exit.ExitLane), Exit.ExitSOnRing),
			nullptr,
			FColor::Red,
			0.f,
			true
		);
	}
}

void ATrafficRoundaboutController::NotifyVehicleEntered(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}
	++GetOuterController()->StatEntered;

	float EntryS = -1.f;

	if (FRoundaboutRequest* Req = FindRequest(Car))
	{
		EntryS = Req->GrantedEntryS;

		if (EntryS < 0.f && Req->ApproachLane.IsValid())
		{
			EntryS = GetEntrySForApproach(Req->ApproachLane.Get());
		}
	}

	// Ya no hay reservas de entrada; se registra la hora para el tiempo de seguimiento del acceso.
	if (const FRoundaboutRequest* Req = FindRequestConst(Car))
	{
		if (Req->ApproachLane.IsValid() && GetWorld())
		{
			LastEntryTimeByApproach.Add(Req->ApproachLane.Get(), GetWorld()->GetTimeSeconds());
			LastEntryCarByApproach.Add(Req->ApproachLane.Get(), Car);
		}
	}

	Requests.RemoveAll([Car](const FRoundaboutRequest& Req)
	{
		return Req.Car.Get() == Car;
	});

	if (bDebugRoundabout)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("[Roundabout] Vehicle entered ring -> active entry reservation | Car=%s EntryS=%.1f"),
			*GetNameSafe(Car),
			EntryS);
	}
}

bool ATrafficRoundaboutController::IsEntryReservedByAnotherRequest(
	const FRoundaboutRequest& CandidateReq,
	float EntryS) const
{
	if (!RingLane || !RingLane->Spline)
	{
		return false;
	}

	if (IsRingAreaReserved(EntryS, EntryReservationCm, CandidateReq.Car.Get()))
	{
		return true;
	}

	const float Len = RingLane->Spline->GetSplineLength();
	if (Len <= KINDA_SMALL_NUMBER)
	{
		return false;
	}

	auto CircularDistance = [Len](float A, float B)
	{
		const float D = FMath::Abs(A - B);
		return FMath::Min(D, Len - D);
	};

	for (const FRoundaboutRequest& Req : Requests)
	{
		if (&Req == &CandidateReq)
		{
			continue;
		}

		if (!Req.bGranted || !Req.Car.IsValid() || !Req.ApproachLane.IsValid())
		{
			continue;
		}

		const float OtherEntryS =
			Req.GrantedEntryS >= 0.f
			? Req.GrantedEntryS
			: GetEntrySForApproach(Req.ApproachLane.Get());

		if (OtherEntryS < 0.f)
		{
			continue;
		}

		if (CircularDistance(EntryS, OtherEntryS) < EntryReservationCm)
		{
			return true;
		}
	}

	return false;
}

float ATrafficRoundaboutController::GetRingLength() const
{
	return (RingLane && RingLane->Spline)
		? RingLane->Spline->GetSplineLength()
		: 0.f;
}

float ATrafficRoundaboutController::NormalizeRingS(float S) const
{
	const float Len = GetRingLength();

	if (Len <= KINDA_SMALL_NUMBER)
	{
		return S;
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
}

float ATrafficRoundaboutController::CircularDistanceOnRing(float A, float B) const
{
	const float Len = GetRingLength();

	if (Len <= KINDA_SMALL_NUMBER)
	{
		return BIG_NUMBER;
	}

	A = NormalizeRingS(A);
	B = NormalizeRingS(B);

	const float D = FMath::Abs(A - B);
	return FMath::Min(D, Len - D);
}

float ATrafficRoundaboutController::ForwardDeltaOnRing(float FromS, float ToS) const
{
	const float Len = GetRingLength();

	if (Len <= KINDA_SMALL_NUMBER)
	{
		return BIG_NUMBER;
	}

	float D = NormalizeRingS(ToS) - NormalizeRingS(FromS);

	if (D < 0.f)
	{
		D += Len;
	}

	return D;
}

void ATrafficRoundaboutController::AddOrRefreshEntryReservation(
	ATrafficCar* Car,
	float EntryS,
	bool bActiveAfterEnter)
{
	if (!Car || EntryS < 0.f || !GetWorld())
	{
		return;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	for (FRoundaboutEntryReservation& R : EntryReservations)
	{
		if (R.Car.Get() == Car)
		{
			R.SOnRing = NormalizeRingS(EntryS);
			R.RadiusCm = bActiveAfterEnter
				? EntryActiveReservationRadiusCm
				: EntryGrantedReservationRadiusCm;

			R.StartTime = Now;
			R.ExpireTime = Now + FMath::Max(0.2f, EntryActiveMaxHoldSec);
			R.bActiveAfterEnter = bActiveAfterEnter;
			return;
		}
	}

	FRoundaboutEntryReservation NewReservation;
	NewReservation.Car = Car;
	NewReservation.SOnRing = NormalizeRingS(EntryS);
	NewReservation.RadiusCm = bActiveAfterEnter
		? EntryActiveReservationRadiusCm
		: EntryGrantedReservationRadiusCm;

	NewReservation.StartTime = Now;
	NewReservation.ExpireTime = Now + FMath::Max(0.2f, EntryActiveMaxHoldSec);
	NewReservation.bActiveAfterEnter = bActiveAfterEnter;

	EntryReservations.Add(NewReservation);
}

void ATrafficRoundaboutController::ReleaseEntryReservation(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	EntryReservations.RemoveAll([Car](const FRoundaboutEntryReservation& R)
	{
		return R.Car.Get() == Car;
	});
}

void ATrafficRoundaboutController::ReleaseExitReservation(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	ExitReservations.RemoveAll([Car](const FRoundaboutExitReservation& R)
	{
		return R.Car.Get() == Car;
	});
}

bool ATrafficRoundaboutController::IsRingAreaReserved(
	float CenterS,
	float RadiusCm,
	const ATrafficCar* IgnoreCar) const
{
	if (!RingLane || !RingLane->Spline)
	{
		return false;
	}

	for (const FRoundaboutEntryReservation& R : EntryReservations)
	{
		if (!R.Car.IsValid())
		{
			continue;
		}

		if (IgnoreCar && R.Car.Get() == IgnoreCar)
		{
			continue;
		}

		const float RequiredDistance = RadiusCm + R.RadiusCm;

		if (CircularDistanceOnRing(CenterS, R.SOnRing) < RequiredDistance)
		{
			return true;
		}
	}

	for (const FRoundaboutExitReservation& R : ExitReservations)
	{
		if (!R.Car.IsValid() || !R.ExitLane.IsValid())
		{
			continue;
		}

		if (IgnoreCar && R.Car.Get() == IgnoreCar)
		{
			continue;
		}

		const float RequiredDistance = RadiusCm + ExitReservationRadiusCm;

		if (CircularDistanceOnRing(CenterS, R.ExitSOnRing) < RequiredDistance)
		{
			return true;
		}
	}

	return false;
}

void ATrafficRoundaboutController::CleanupReservations()
{
	if (!GetWorld())
	{
		return;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	EntryReservations.RemoveAll([this, Now](const FRoundaboutEntryReservation& R)
	{
		if (!R.Car.IsValid())
		{
			return true;
		}

		if (Now > R.ExpireTime)
		{
			return true;
		}

		// Si la reserva ya corresponde a un coche que entró,
		// la liberamos cuando haya avanzado lo suficiente dentro del anillo.
		if (R.bActiveAfterEnter && RingLane && RingLane->VehicleList)
		{
			float CurrentS = -1.f;

			if (RingLane->VehicleList->GetDistanceOf(R.Car.Get(), CurrentS))
			{
				const float Travelled = ForwardDeltaOnRing(R.SOnRing, CurrentS);

				if (Travelled >= EntryActiveClearDistanceCm)
				{
					return true;
				}
			}
		}

		return false;
	});

	ExitReservations.RemoveAll([Now](const FRoundaboutExitReservation& R)
	{
		return !R.Car.IsValid()
			|| !R.ExitLane.IsValid()
			|| Now > R.ExpireTime;
	});
}

bool ATrafficRoundaboutController::TryAcquireExitReservation(
	ATrafficCar* Car,
	ASplineRoad* ExitLane)
{
	if (!Car || !ExitLane || !GetWorld())
	{
		return false;
	}

	CleanupReservations();

	const float ExitS = GetExitSForExitLane(ExitLane);

	if (ExitS < 0.f)
	{
		return false;
	}

	const float Now = GetWorld()->GetTimeSeconds();

	for (FRoundaboutExitReservation& R : ExitReservations)
	{
		if (R.Car.Get() == Car)
		{
			if (R.ExitLane.Get() == ExitLane)
			{
				R.ExpireTime = Now + FMath::Max(0.2f, ExitReservationHoldSec);
				return true;
			}

			return false;
		}
	}

	// Salir nunca se bloquea por reservas: ni por la entrada del mismo ramal (esta a menos de 10 m de la salida y,
	// con cola en el acceso, siempre reservada) ni por otro coche que sale por la misma salida delante. Antes los
	// coches perdian su salida, daban otra vuelta y el anillo se llenaba hasta bloquearse. Lo unico que impide
	// salir es que el carril de salida este ocupado (IsDesiredRoundaboutExitBlocked, en el coche).
	FRoundaboutExitReservation NewReservation;
	NewReservation.Car = Car;
	NewReservation.ExitLane = ExitLane;
	NewReservation.ExitSOnRing = NormalizeRingS(ExitS);
	NewReservation.StartTime = Now;
	NewReservation.ExpireTime = Now + FMath::Max(0.2f, ExitReservationHoldSec);

	ExitReservations.Add(NewReservation);

	if (bDebugRoundabout)
	{
		UE_LOG(LogTrafficCar, Log,
			TEXT("[Roundabout] Exit reservation -> Car=%s Exit=%s ExitS=%.1f"),
			*GetNameSafe(Car),
			*GetNameSafe(ExitLane),
			ExitS);
	}

	return true;
}

bool ATrafficRoundaboutController::HasExitReservation(
	const ATrafficCar* Car,
	const ASplineRoad* ExitLane) const
{
	if (!Car || !ExitLane)
	{
		return false;
	}

	for (const FRoundaboutExitReservation& R : ExitReservations)
	{
		if (R.Car.Get() == Car && R.ExitLane.Get() == ExitLane)
		{
			return true;
		}
	}

	return false;
}

void ATrafficRoundaboutController::NotifyVehicleExitedRing(ATrafficCar* Car)
{
	if (!Car)
	{
		return;
	}

	ReleaseEntryReservation(Car);
	ReleaseExitReservation(Car);
}

bool ATrafficRoundaboutController::IsPastEntryLine(const FRoundaboutRequest& Req, bool bIncludeStopDistance) const
{
	const ASplineRoad* Approach = Req.ApproachLane.Get();
	const ATrafficCar* Car = Req.Car.Get();
	if (!Approach || !Car)
	{
		return false;
	}
	// Desde el morro (GetDistanceToEnd es la del centro): comprometido a menos de 0,5 m de la linea o pasado, o
	// si ya no puede parar antes de la linea con una frenada comoda (3 m/s2). Antes contaba desde el centro y el
	// coche perdia el permiso con el morro ya en la boca: paraba, arrancaba y volvia a parar pasada la linea.
	const float FrontToLineCm = GetDistanceToEnd(Car, Approach) - Car->VehicleLengthCm * 0.5f - Approach->RoundaboutStopLineDistanceCm;
	const float V = FMath::Max(0.f, Car->GetForwardSpeedMs() * 100.f);
	const float StopDistCm = V * V / (2.f * 300.f);
	return FrontToLineCm < 50.f || (bIncludeStopDistance && FrontToLineCm < StopDistCm) || GetDistanceToEnd(Car, Approach) < EntryCommitDistanceCm;
}

bool ATrafficRoundaboutController::IsRequestCloseEnoughToEntry(const FRoundaboutRequest& Req) const
{
	if (!Req.Car.IsValid() || !Req.ApproachLane.IsValid())
	{
		return false;
	}

	const float DistToEnd = GetDistanceToEnd(Req.Car.Get(), Req.ApproachLane.Get());
	const float LookAheadCm = Req.ApproachLane->RoundaboutStopLineDistanceCm + EntryLookAheadCm;

	return DistToEnd <= FMath::Max3(150.f, EntryGrantMaxDistanceCm, LookAheadCm);
}