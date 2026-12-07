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
#include "HAL/IConsoleManager.h"

// Ventana del traspaso interior -> exterior. Con 9 s y 0,6 vueltas la glorieta Eje101 se bloqueaba, pero era por el punto
// de mira recortado en la union del anillo (corregido 2026-12-06): ahora 6 s y 9 s van estables (colas 36 y 24 a los 13 min).
static TAutoConsoleVariable<float> CVarRbxTransferWinMaxSec(
	TEXT("traffic.Glorieta.TraspasoVentanaMaxSeg"), 6.f,
	TEXT("Segundos (a la velocidad actual) antes de la salida a partir de los que un coche del anillo interior intenta pasarse al exterior."));
static TAutoConsoleVariable<float> CVarRbxTransferWinMaxLap(
	TEXT("traffic.Glorieta.TraspasoVentanaMaxVuelta"), 0.5f,
	TEXT("Fraccion de vuelta maxima de esa ventana."));

static TAutoConsoleVariable<int32> CVarRbxLogTransferGap(
	TEXT("traffic.Glorieta.RegistroHuecoTraspaso"), 0,
	TEXT("1: una linea GLORIETA_TRASPASO_HUECO por cada intento de traspaso al exterior sin hueco, con el motivo."));
// Traspaso con intermitente y cortesia (como el cambio de carril de autovia): el de dentro senaliza con antelacion y el
// primero de detras en el anillo de destino, si es cortes, afloja y le abre hueco; con ese hueco cedido basta el de un
// cambio de carril en marcha. Sin ello, en trafico denso el hueco no salia nunca (Eje103_anillo1 -> Nuevo_033: coches
// con 6-10 vueltas de mas, 2026-12-07).
static TAutoConsoleVariable<int32> CVarRbxCourtesy(
	TEXT("traffic.Glorieta.TraspasoCortesia"), 1,
	TEXT("0: nadie cede al que se pasa de anillo. 1: ceden los conductores corteses (como en autovia). 2: todos."));
static TAutoConsoleVariable<float> CVarRbxSignalSec(
	TEXT("traffic.Glorieta.TraspasoIntermitenteSeg"), 4.f,
	TEXT("Segundos antes de la ventana de traspaso en los que el coche ya pone el intermitente."));
static TAutoConsoleVariable<float> CVarRbxCededGapSec(
	TEXT("traffic.Glorieta.TraspasoHuecoCedidoSeg"), 1.2f,
	TEXT("Con el de detras cediendo: segundos que se le piden despues de llegar al punto (hueco de cambio de carril en marcha)."));
static TAutoConsoleVariable<float> CVarRbxTransferMidSec(
	TEXT("traffic.Glorieta.TraspasoMedioSeg"), 8.f,
	TEXT("Desde el anillo mas interior: segundos antes de la ventana del exterior en los que ya se pasa al carril del medio (0: no)."));

using namespace TrafficCarPrivate;

namespace
{
	ATrafficRoundaboutController* RbOuterOf(const ASplineRoad* A)
	{
		ATrafficRoundaboutController* C = A ? A->RoundaboutController : nullptr;
		return C ? C->GetOuterController() : nullptr;
	}

	float RbRoadLenCm(const ASplineRoad* R)
	{
		return R && R->Spline ? R->Spline->GetSplineLength() : 0.f;
	}

	FVector RbRoadEnd(const ASplineRoad* R)
	{
		return R->Spline->GetLocationAtSplinePoint(R->Spline->GetNumberOfSplinePoints() - 1, ESplineCoordinateSpace::World);
	}

	/** Accesos a glorieta alcanzables desde From por NextRoads (sin atravesar anillos) empezando a menos de BudgetCm. */
	void CollectRoundaboutApproaches(const ASplineRoad* From, float BudgetCm, int32 Hops, TArray<const ASplineRoad*>& Out,
		TSet<const ASplineRoad*>& Seen)
	{
		if (!From || !From->Spline || Hops < 0 || BudgetCm < 0.f || Seen.Contains(From))
		{
			return;
		}
		Seen.Add(From);
		if (From->bIsRoundaboutApproach && From->RoundaboutController)
		{
			Out.AddUnique(From);
			return;
		}
		if (From->bIsRoundaboutRing)
		{
			return;
		}
		const float Rest = BudgetCm - RbRoadLenCm(From);
		for (const ASplineRoad* N : From->NextRoads)
		{
			CollectRoundaboutApproaches(N, Rest, Hops - 1, Out, Seen);
		}
	}
}

void ATrafficCar::ClearRoundaboutPlan()
{
	RbPlanCtrl = nullptr;
	RbPlanExit = nullptr;
	RbPlanLane = -1;
	RbPlanRank = -1;
}

uint32 ATrafficCar::GetRoundaboutPlanReachMask(const ASplineRoad* Road) const
{
	if (!RbPlanCtrl || !Road)
	{
		return 0;
	}
	TArray<const ASplineRoad*> Found;
	TSet<const ASplineRoad*> Seen;
	CollectRoundaboutApproaches(Road, 1.5f * RoundaboutPlanAheadCm, 10, Found, Seen);
	uint32 Mask = 0;
	for (const ASplineRoad* A : Found)
	{
		if (RbOuterOf(A) == RbPlanCtrl)
		{
			Mask |= 1u << FMath::Clamp(A->RoundaboutController->GetRingLevel(), 0, 31);
		}
	}
	return Mask;
}

void ATrafficCar::UpdateRoundaboutPlan()
{
	if (!SplineActor || SplineActor == RbPlanCheckedRoad)
	{
		return;
	}
	RbPlanCheckedRoad = SplineActor;
	// -TrafficSinPlanGlorieta: sin plan (comparar con el comportamiento anterior).
	static const bool bCmdSinPlan = FParse::Param(FCommandLine::Get(), TEXT("TrafficSinPlanGlorieta"));
	if (!bRoundaboutLanePlanning || bCmdSinPlan || SplineActor->bIsRoundaboutRing || !SplineActor->Spline)
	{
		// En el anillo el plan ya se ha usado (la salida va en DesiredRoundaboutExitRoad).
		ClearRoundaboutPlan();
		return;
	}

	TArray<const ASplineRoad*> Found;
	TSet<const ASplineRoad*> Seen;
	const float S = GetCachedDistanceAlongSpline(SplineActor->Spline);
	CollectRoundaboutApproaches(SplineActor, RoundaboutPlanAheadCm + S, 10, Found, Seen);
	ATrafficRoundaboutController* Outer = Found.Num() > 0 ? RbOuterOf(Found[0]) : nullptr;
	if (!Outer || !Outer->RingLane || !Outer->RingLane->Spline)
	{
		ClearRoundaboutPlan();
		return;
	}
	if (RbPlanCtrl == Outer && RbPlanExit)
	{
		return; // ya planificado (cambio de carril o pieza siguiente camino de la misma glorieta)
	}
	ClearRoundaboutPlan();

	// Referencia: el acceso alcanzable mas a la derecha (nivel de anillo mas bajo).
	const ASplineRoad* Ref = nullptr;
	for (const ASplineRoad* A : Found)
	{
		if (RbOuterOf(A) == Outer && (!Ref || A->RoundaboutController->GetRingLevel() < Ref->RoundaboutController->GetRingLevel()))
		{
			Ref = A;
		}
	}
	const FVector RefEnd = RbRoadEnd(Ref);

	// Carriles del ramal: accesos de la glorieta (todos sus anillos) que acaban a menos de 30 m del de referencia.
	int32 NumLanes = 1;
	auto Scan = [&](const ATrafficRoundaboutController* C)
	{
		for (const FRoundaboutEntry& E : C->Entries)
		{
			if (E.ApproachLane && E.ApproachLane->Spline && FVector::Dist2D(RbRoadEnd(E.ApproachLane), RefEnd) < 3000.f)
			{
				NumLanes = FMath::Max(NumLanes, C->GetRingLevel() + 1);
			}
		}
	};
	Scan(Outer);
	for (const ATrafficRoundaboutController* In : Outer->InnerRings)
	{
		if (In)
		{
			Scan(In);
		}
	}

	// Salidas por orden desde la entrada.
	const USplineComponent* RS = Outer->RingLane->Spline;
	const float RLen = RS->GetSplineLength();
	const float EntryS = RS->GetDistanceAlongSplineAtSplineInputKey(RS->FindInputKeyClosestToWorldLocation(RefEnd));
	struct FEx { ASplineRoad* Lane; float D; float W; };
	TArray<FEx> Ex;
	for (const FRoundaboutExit& X : Outer->Exits)
	{
		if (X.ExitLane && X.ExitLane->Spline && X.ExitLane->VehicleList && RLen > 1.f)
		{
			Ex.Add({ X.ExitLane, FMath::Fmod(X.ExitSOnRing - EntryS + 2.f * RLen, RLen), FMath::Max(0.f, X.Weight) });
		}
	}
	if (Ex.Num() == 0)
	{
		return;
	}
	Ex.Sort([](const FEx& A, const FEx& B) { return A.D < B.D; });
	const int32 NE = Ex.Num();

	// Carril segun el puesto de la salida: la primera por el derecho, las lejanas por los izquierdos.
	auto LaneFor = [NE, NumLanes](int32 R)
	{
		if (NumLanes <= 1 || NE <= 1 || R == 0)
		{
			return 0;
		}
		return FMath::Clamp(FMath::RoundToInt((float)R / (float)(NE - 1) * (float)(NumLanes - 1)), 0, NumLanes - 1);
	};

	// Solo salidas cuyo carril se puede alcanzar desde aqui o desde los carriles de al lado.
	uint32 Mask = 0;
	RbPlanCtrl = Outer; // GetRoundaboutPlanReachMask filtra por la glorieta del plan
	for (const ASplineRoad* R : { (const ASplineRoad*)SplineActor, (const ASplineRoad*)SplineActor->LeftParallel, (const ASplineRoad*)SplineActor->RightParallel })
	{
		Mask |= GetRoundaboutPlanReachMask(R);
	}
	TArray<int32> Cand;
	for (int32 R = 0; R < NE; ++R)
	{
		if (Mask == 0 || (Mask & (1u << LaneFor(R))))
		{
			Cand.Add(R);
		}
	}
	if (Cand.Num() == 0)
	{
		for (int32 R = 0; R < NE; ++R)
		{
			Cand.Add(R);
		}
	}

	// Cambio de sentido: la ultima salida, si queda cerca antes de la entrada (menos de un cuarto de vuelta).
	int32 Rank = INDEX_NONE;
	const int32 UTurn = NE - 1;
	const bool bIsUTurn = NE > 1 && (RLen - Ex[UTurn].D) < 0.25f * RLen;
	if (bIsUTurn && Cand.Contains(UTurn))
	{
		if (FMath::FRand() < FMath::Clamp(Outer->UTurnShare, 0.f, 1.f))
		{
			Rank = UTurn;
		}
		else if (Cand.Num() > 1)
		{
			Cand.Remove(UTurn);
		}
	}
	if (Rank == INDEX_NONE)
	{
		float Sum = 0.f;
		for (const int32 R : Cand)
		{
			Sum += Ex[R].W;
		}
		Rank = Cand[FMath::RandRange(0, Cand.Num() - 1)];
		if (Sum > KINDA_SMALL_NUMBER)
		{
			float X = FMath::FRand() * Sum;
			for (const int32 R : Cand)
			{
				X -= Ex[R].W;
				if (X <= 0.f)
				{
					Rank = R;
					break;
				}
			}
		}
	}

	RbPlanExit = Ex[Rank].Lane;
	RbPlanRank = Rank;
	RbPlanLane = LaneFor(Rank);
	++Outer->StatPlans;
}

bool ATrafficCar::GetRoundaboutPlanLaneChange(ASplineRoad*& OutLane, bool& bOutHold) const
{
	OutLane = nullptr;
	bOutHold = false;
	if (!RbPlanCtrl || RbPlanLane < 0 || !SplineActor || SplineActor->bIsRoundaboutRing || SplineActor->bIsRoundaboutExit)
	{
		return false;
	}
	const uint32 Want = 1u << RbPlanLane;
	const uint32 Mine = GetRoundaboutPlanReachMask(SplineActor);
	if (Mine == 0)
	{
		return false; // este carril no lleva a la glorieta del plan
	}
	if (Mine & Want)
	{
		bOutHold = true; // ya va por un carril que lleva al bueno: no cambiarse por gusto
		return false;
	}
	ASplineRoad* Best = nullptr;
	for (ASplineRoad* C : { SplineActor->LeftParallel, SplineActor->RightParallel })
	{
		if (C && C->Spline && C->VehicleList && (GetRoundaboutPlanReachMask(C) & Want))
		{
			Best = C;
			break;
		}
	}
	if (!Best)
	{
		// Ningun vecino lleva directamente: acercarse hacia el lado bueno (bit k = carril k contando desde la derecha).
		const int32 MyMax = 31 - FMath::CountLeadingZeros(Mine);
		const int32 MyMin = FMath::CountTrailingZeros(Mine);
		ASplineRoad* Dir = RbPlanLane > MyMax ? SplineActor->LeftParallel : (RbPlanLane < MyMin ? SplineActor->RightParallel : nullptr);
		if (Dir && Dir->Spline && Dir->VehicleList && GetRoundaboutPlanReachMask(Dir) != 0)
		{
			Best = Dir;
		}
	}
	if (!Best)
	{
		return false;
	}
	// Mismas restricciones que un cambio normal (nada desde/hacia accesos de glorieta o cruce, ni a un carril que se
	// pierde), sin cambiarse nada mas nacer y con sitio por delante para la maniobra.
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	const float DistToEnd = SplineActor->Spline->GetSplineLength() - GetCachedDistanceAlongSpline(SplineActor->Spline);
	// Tambien en el destino: Eje81D_M1 tenia de vecino a Eje81D_M0, de 20 m; los que se pasaban a el en el metro 15 se
	// quedaban atravesados al acabarse el carril a mitad de maniobra.
	const float TargetDistToEnd = Best->Spline->GetSplineLength() - GetCachedDistanceAlongSpline(Best->Spline);
	if (!IsLaneChangeCandidateAllowed(Best) || Now - SpawnTime < SpawnGraceTime || DistToEnd < 2500.f || TargetDistToEnd < 2500.f)
	{
		return false;
	}
	OutLane = Best;
	return true;
}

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

	ATrafficRoundaboutController* OuterCtrl = ActiveRoundaboutController->GetOuterController();

	// Salida que quedaba de la glorieta anterior (salida que lleva directa a otro acceso): no vale aqui.
	if (DesiredRoundaboutExitRoad && RbOuterOf(DesiredRoundaboutExitRoad) != OuterCtrl)
	{
		DesiredRoundaboutExitRoad = nullptr;
	}

	if (DesiredRoundaboutExitRoad && DesiredRoundaboutExitRoad->Spline && DesiredRoundaboutExitRoad->VehicleList)
	{
		return;
	}

	// Salida decidida antes de llegar (UpdateRoundaboutPlan). Desde un carril interior no se toma la primera salida.
	if (RbPlanCtrl == OuterCtrl && RbPlanExit && RbPlanExit->Spline && RbPlanExit->VehicleList)
	{
		const int32 MyLevel = ActiveRoundaboutController->GetRingLevel();
		++OuterCtrl->StatPlanArrivals;
		if (MyLevel == RbPlanLane)
		{
			++OuterCtrl->StatPlanLaneOk;
		}
		ASplineRoad* PlanExit = RbPlanExit;
		const int32 PlanRank = RbPlanRank;
		ClearRoundaboutPlan(); // usado (o descartado): no se cuenta dos veces
		if (!(MyLevel > 0 && PlanRank == 0))
		{
			++OuterCtrl->StatPlanExitKept;
			DesiredRoundaboutExitRoad = PlanExit;
			return;
		}
	}

	auto PickWeighted = [](const TArray<ASplineRoad*>& L, const ATrafficRoundaboutController* C) -> ASplineRoad*
	{
		float Sum = 0.f;
		for (const ASplineRoad* X : L)
		{
			Sum += C->GetExitWeight(X);
		}
		if (Sum <= KINDA_SMALL_NUMBER)
		{
			return L[FMath::RandRange(0, L.Num() - 1)];
		}
		float R = FMath::FRand() * Sum;
		for (ASplineRoad* X : L)
		{
			R -= C->GetExitWeight(X);
			if (R <= 0.f)
			{
				return X;
			}
		}
		return L.Last();
	};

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
		DesiredRoundaboutExitRoad = PickWeighted(ValidExits, ExitCtrl);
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

	DesiredRoundaboutExitRoad = PickWeighted(ValidExits, ActiveRoundaboutController);
}

void ATrafficCar::UpdateRoundaboutState()
{
	UpdateRoundaboutPlan();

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

namespace
{
	FString RbxNm(const AActor* A)
	{
#if WITH_EDITOR
		return A ? A->GetActorLabel() : TEXT("-");
#else
		return GetNameSafe(A);
#endif
	}
}

bool ATrafficCar::TryRoundaboutRingTransfer()
{
	ATrafficRoundaboutController* Outer = ActiveRoundaboutController ? ActiveRoundaboutController->OuterRing : nullptr;
	if (!Outer || !Outer->RingLane || !Outer->RingLane->Spline || !DesiredRoundaboutExitRoad || !GetWorld())
	{
		return false;
	}
	const float Now = GetWorld()->GetTimeSeconds();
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
	// Ventana: entre ~2,5 s y ~6 s antes de la salida (y no mas de media vuelta). Con 1,2-3,5 s y el punto de llegada a
	// 4 m, el coche llegaba al exterior a 4-10 m de la salida y giraba 35 grados de golpe: en Artaza (salida Eje71D_M0,
	// 9 m despues de la entrada Nuevo_004) se salian de la glorieta contra el bordillo.
	const float Lead = FMath::Max(800.f, 1.0f * V);
	const float WinMin = FMath::Max(Lead + 800.f, 2.5f * V);
	// Ventana configurable (traffic.Glorieta.TraspasoVentanaMax*). Ampliada a ~9 s, la glorieta Eje101 se bloqueaba a los
	// 3-7 min; la causa era el punto de mira recortado en la union del anillo (ver CalculateSteeringInput), no la ventana.
	const float WinMax = FMath::Min(FMath::Clamp(CVarRbxTransferWinMaxLap.GetValueOnGameThread(), 0.1f, 0.9f) * OLen,
		FMath::Max(4000.f, FMath::Max(3.f, CVarRbxTransferWinMaxSec.GetValueOnGameThread()) * V));
	RbxPass.TrWinMin = WinMin;
	RbxPass.TrWinMax = WinMax;
	RbxTrackPass(Outer->RingLane, DistToExit, OLen, true);
	// Desde el mas interior: el carril del medio, que hay que cruzar camino del exterior.
	ATrafficRoundaboutController* Mid = nullptr;
	for (ATrafficRoundaboutController* R : ActiveRoundaboutController->YieldToRings)
	{
		if (R && R != Outer && R != ActiveRoundaboutController && R->RingLane && R->RingLane->Spline)
		{
			Mid = R;
			break;
		}
	}
	const bool bInWindow = DistToExit >= WinMin && DistToExit <= WinMax;
	// Paso previo al carril del medio, unos segundos antes de la ventana: cruzar los dos a la vez pedia dos huecos al mismo
	// tiempo en ~3,5 s y casi nunca salian (Eje101_anillo2: ~165 traspasos perdidos en 13 min, 2026-12-07).
	const float MidWinMax = Mid ? FMath::Min(0.9f * OLen, WinMax + FMath::Max(0.f, CVarRbxTransferMidSec.GetValueOnGameThread()) * V) : -1.f;
	const bool bInMidWindow = Mid && DistToExit > WinMax && DistToExit <= MidWinMax;
	// Intermitente: desde unos segundos antes de la ventana (desde el mas interior, mientras busca el carril del medio).
	const bool bCourtesyOn = CVarRbxCourtesy.GetValueOnGameThread() > 0;
	const float SignalMax = Mid ? MidWinMax : FMath::Min(0.9f * OLen, WinMax + FMath::Max(0.f, CVarRbxSignalSec.GetValueOnGameThread()) * V);
	const bool bInSignal = bCourtesyOn && DistToExit >= WinMin && DistToExit <= SignalMax;
	if (!bInWindow && !bInMidWindow && !bInSignal)
	{
		return false;
	}
	// Solo desde su anillo de verdad: el que entra al anillo interior pasa a el con permiso aun a 14 m, en la linea de
	// parada; si pedia el traspaso mientras cruzaba el exterior quedaba "en el exterior" parado y atravesado delante
	// de otra entrada (Eje101, Eje104I_M4, 2026-12-06).
	if (SplineActor && SplineActor->Spline &&
		FVector::Dist2D(GetActorLocation(), SplineActor->Spline->FindLocationClosestToWorldLocation(GetActorLocation(), ESplineCoordinateSpace::World)) > 120.f)
	{
		return false;
	}
	if (LaneChangeState != ELaneChangeState::None)
	{
		RbxPass.TrLaneChange += bInWindow ? 1 : 0;
		return false;
	}
	if (bInSignal)
	{
		RbxSignalUntil = Now + 0.3f;
		RbxSignalRing = Mid ? Mid->RingLane : Outer->RingLane;
	}
	if (!bInWindow && !bInMidWindow)
	{
		return false;
	}
	if (Now - RingTransferLastTrySec < 0.25f)
	{
		return false;
	}
	RingTransferLastTrySec = Now;
	RbxPass.TrTries += bInWindow ? 1 : 0;

	// Cede al carril de destino como si entrase en el (hueco critico algo reducido: ya va en marcha y en paralelo).
	// No bajarlo al de un cambio de carril (probado 2026-12-06 con 1,2 s): con el exterior cargado el coche tenia que
	// frenar a mitad del cambio, se quedaba parado entre los dos carriles tapando ambos y la glorieta se bloqueaba.
	const float MyEtaSec = 0.f;
	const float GapFactor = FMath::Clamp(GetDriverGapFactor(), 0.7f, 1.4f);
	auto RequiredSecFor = [GapFactor](const ATrafficRoundaboutController* R)
	{
		return 0.8f * R->EntryCriticalGapSec * GapFactor;
	};
	// Hueco en el anillo R: el de entrada; o, si el que queda detras del punto me esta cediendo, el de un cambio de carril
	// en marcha (cuenta lo que tardo yo en llegar al punto y le pide traffic.Glorieta.TraspasoHuecoCedidoSeg).
	auto GapOk = [&](const ATrafficRoundaboutController* R, const FVector& TargetP, bool& bOutCeded) -> bool
	{
		bOutCeded = false;
		if (R->AcceptsGapAt(this, TargetP, MyEtaSec, RequiredSecFor(R)))
		{
			return true;
		}
		if (!bCourtesyOn || !R->RingLane || !R->RingLane->Spline || !R->RingLane->VehicleList)
		{
			return false;
		}
		const USplineComponent* RS = R->RingLane->Spline;
		const float S = RS->GetDistanceAlongSplineAtSplineInputKey(RS->FindInputKeyClosestToWorldLocation(TargetP));
		AActor* Pred = nullptr;
		AActor* Succ = nullptr;
		R->RingLane->VehicleList->GetNeighborsByDistance(S, Pred, Succ);
		const ATrafficCar* F = Cast<ATrafficCar>(Pred);
		if (!F || F->RbxYieldingTo.Get() != this)
		{
			return false;
		}
		bOutCeded = R->AcceptsGapAt(this, TargetP, Lead / V, FMath::Max(0.5f, CVarRbxCededGapSec.GetValueOnGameThread()) * GapFactor);
		return bOutCeded;
	};
	// Orden de paso (CanCommitTransitionToRoad: sitio delante y detras del punto). Si no cabe se espera sin darla: al
	// rechazarla frenaba al coche en su anillo (freno 0,85 cada 0,25 s).
	auto CommitTo = [&](ATrafficRoundaboutController* To, float TargetS) -> bool
	{
		ATrafficCar* FrontCar = nullptr;
		float FrontGap = BIG_NUMBER;
		bRbxRingTransferCommit = true;
		const bool bFits = CanCommitTransitionToRoad(To->RingLane, TargetS, FrontCar, FrontGap);
		const bool bOk = bFits && CommitRoadTransitionExplicitS(To->RingLane, TargetS);
		bRbxRingTransferCommit = false;
		if (!bOk)
		{
			RbxPass.TrCommitFails += bInWindow ? 1 : 0;
			if (!bFits)
			{
				UE_LOG(LogTemp, Display,
					TEXT("GLORIETA_TRASPASO_ORDEN coche=%s anillo=%s a=%s salida=%s a %.0f cm vel=%.0f delante=%s hueco_delante=%.0f vel_delante=%.0f"),
					*GetName(), *RbxNm(SplineActor), *RbxNm(To->RingLane), *RbxNm(DesiredRoundaboutExitRoad), DistToExit,
					GetForwardSpeedCmps() * 0.036f, *GetNameSafe(FrontCar), FrontGap >= BIG_NUMBER ? -1.f : FrontGap,
					FrontCar ? FrontCar->GetForwardSpeedCmps() * 0.036f : -1.f);
			}
			return false;
		}
		return true;
	};
	// Nadie con permiso de entrada por un acceso va a pasar cerca del cambio: el que se pasaba al carril del medio justo
	// donde entraba otro desde Eje114I_M8 se quedaba atravesado entre los dos carriles y cerraba la glorieta Eje101
	// (2026-12-07). El hueco de arriba solo ve a los que ya circulan por el anillo.
	auto EntryClash = [&](const FVector& TargetP) -> bool
	{
		const bool bClash = Outer->HasPendingEntryNear(this, TargetP, 800.f, 3.5f);
		if (bClash && CVarRbxLogTransferGap.GetValueOnGameThread() > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("GLORIETA_TRASPASO_ENTRADA coche=%s anillo=%s salida=%s a %.0f cm | %s"),
				*GetName(), *RbxNm(SplineActor), *RbxNm(DesiredRoundaboutExitRoad), DistToExit, *Outer->GetLastWhy());
		}
		return bClash;
	};
	ATrafficRoundaboutController* Inner = ActiveRoundaboutController;
	const ASplineRoad* FromRing = SplineActor;
	auto Arrive = [&](ATrafficRoundaboutController* To, float TargetS)
	{
		RbxNoteEnter(FromRing);
		Inner->NotifyVehicleExitedRing(this);
		ActiveRoundaboutController = To;
		RoundaboutEntryStartSOnRing = TargetS;
		RoundaboutEntryStartTime = Now;
		bRbxTransferred = true;
		RbxResetPass();
	};

	// 1) Directo al exterior (desde el mas interior, cruzando tambien el del medio).
	if (bInWindow)
	{
		// Diagonal larga (a 8 m o 1 s por delante): cruzar 4 m de carril en 4 m de avance era girar en seco.
		const float TargetS = FMath::Fmod(MyOS + Lead, OLen);
		const FVector TargetP = OS->GetLocationAtDistanceAlongSpline(TargetS, ESplineCoordinateSpace::World);
		bool bCededOuter = false, bCededMid = false;
		bool bGap = GapOk(Outer, TargetP, bCededOuter);
		RbxPass.TrOuterGap += bGap ? 0 : 1;
		if (!bGap && CVarRbxLogTransferGap.GetValueOnGameThread() > 0)
		{
			UE_LOG(LogTemp, Display, TEXT("GLORIETA_TRASPASO_HUECO coche=%s anillo=%s salida=%s a %.0f cm vel=%.0f pide=%.1f s | %s"),
				*GetName(), *RbxNm(SplineActor), *RbxNm(DesiredRoundaboutExitRoad), DistToExit, GetForwardSpeedCmps() * 0.036f,
				RequiredSecFor(Outer), *Outer->GetLastWhy());
		}
		if (bGap && Mid && !GapOk(Mid, TargetP, bCededMid))
		{
			++RbxPass.TrMidGap;
			bGap = false;
		}
		if (bGap && EntryClash(TargetP))
		{
			++RbxPass.TrOuterGap;
			bGap = false;
		}
		if (bGap && CommitTo(Outer, TargetS))
		{
			if (bCededOuter || bCededMid)
			{
				++Outer->GetOuterController()->StatCededTransfers;
			}
			++Outer->GetOuterController()->StatTransfers;
			Arrive(Outer, TargetS);
			return true;
		}
	}
	// 2) Desde el mas interior: primero al del medio (de ahi al exterior con su propia ventana).
	if (Mid && CVarRbxTransferMidSec.GetValueOnGameThread() > 0.f)
	{
		USplineComponent* MS = Mid->RingLane->Spline;
		const float MLen = MS->GetSplineLength();
		if (MLen < 100.f)
		{
			return false;
		}
		const float MyMS = MS->GetDistanceAlongSplineAtSplineInputKey(MS->FindInputKeyClosestToWorldLocation(GetActorLocation()));
		const float TargetS = FMath::Fmod(MyMS + Lead, MLen);
		const FVector TargetP = MS->GetLocationAtDistanceAlongSpline(TargetS, ESplineCoordinateSpace::World);
		bool bCeded = false;
		if (GapOk(Mid, TargetP, bCeded) && !EntryClash(TargetP) && CommitTo(Mid, TargetS))
		{
			if (bCeded)
			{
				++Outer->GetOuterController()->StatCededTransfers;
			}
			UE_LOG(LogTemp, Display, TEXT("GLORIETA_PASO_MEDIO coche=%s de=%s a=%s salida=%s a %.0f cm en_ventana=%d"),
				*GetName(), *RbxNm(FromRing), *RbxNm(Mid->RingLane), *RbxNm(DesiredRoundaboutExitRoad), DistToExit, bInWindow ? 1 : 0);
			Arrive(Mid, TargetS);
			return true;
		}
	}
	return false;
}

float ATrafficCar::RbxCourtesyCapCmps()
{
	const ATrafficCar* Prev = RbxYieldingTo.Get();
	RbxYieldingTo = nullptr;
	const int32 Mode = CVarRbxCourtesy.GetValueOnGameThread();
	ATrafficRoundaboutController* Ctrl = ActiveRoundaboutController;
	UWorld* W = GetWorld();
	if (Mode <= 0 || !W || !Ctrl || !SplineActor || !SplineActor->bIsRoundaboutRing || Ctrl->RingLane != SplineActor ||
		!SplineActor->Spline || !SplineActor->VehicleList || LaneChangeState != ELaneChangeState::None)
	{
		return BIG_NUMBER;
	}
	// Solo los conductores corteses (mismo criterio que en autovia: los muy decididos no ceden).
	if (Mode == 1 && MobilPoliteness * FMath::Lerp(1.5f, 0.5f, FMath::Clamp((GetDriverDecisiveness() + 2.f) / 4.f, 0.f, 1.f)) < 0.2f)
	{
		return BIG_NUMBER;
	}
	ATrafficRoundaboutController* OuterCtrl = Ctrl->GetOuterController();
	if (!OuterCtrl || OuterCtrl->InnerRings.Num() == 0)
	{
		return BIG_NUMBER;
	}
	const float Now = W->GetTimeSeconds();
	const USplineComponent* MyS = SplineActor->Spline;
	const float Len = MyS->GetSplineLength();
	if (Len < 100.f)
	{
		return BIG_NUMBER;
	}
	const float MySd = GetCachedDistanceAlongSpline(MyS);
	const float MyV = FMath::Max(0.f, GetForwardSpeedCmps());
	const float MyExitS = DesiredRoundaboutExitRoad ? Ctrl->GetExitSForExitLane(DesiredRoundaboutExitRoad) : -1.f;
	float Cap = BIG_NUMBER;
	const ATrafficCar* Best = nullptr;

	auto Consider = [&](const ATrafficCar* R)
	{
		if (!R || R == this || !R->IsPoolActive() || R->RbxSignalRing != SplineActor || R->RbxSignalUntil < Now)
		{
			return;
		}
		// Parado o casi: no se le espera (esperarle bloquearia los dos carriles).
		const float RV = R->GetForwardSpeedCmps();
		if (RV < 300.f)
		{
			return;
		}
		const float RS = MyS->GetDistanceAlongSplineAtSplineInputKey(MyS->FindInputKeyClosestToWorldLocation(R->GetActorLocation()));
		float D = FMath::Fmod(RS - MySd + 2.f * Len, Len);
		if (D > 0.5f * Len)
		{
			D -= Len;
		}
		// A mi altura o por delante (hasta 2 m por detras de mi).
		if (D < -200.f || D > 3000.f)
		{
			return;
		}
		// Si salgo antes de que el llegue a mi carril no le estorbo.
		if (MyExitS >= 0.f && FMath::Fmod(MyExitS - MySd + 2.f * Len, Len) < D + 1000.f)
		{
			return;
		}
		// Solo el primero que queda detras de el en mi anillo.
		AActor* Pred = nullptr;
		AActor* Succ = nullptr;
		SplineActor->VehicleList->GetNeighborsByDistance(RS, Pred, Succ);
		if (Pred != this && !(D < 0.f && Succ == this))
		{
			return;
		}
		// Lider virtual a su altura: quedar ~1,2 s + longitudes detras de el, aflojando suave (como mucho ~9 km/h menos).
		const float Keep = 1.15f * FMath::Max(0.5f, CVarRbxCededGapSec.GetValueOnGameThread()) * RV +
			0.5f * (VehicleLengthCm + R->VehicleLengthCm) + 300.f;
		const float C = FMath::Max(FMath::Max(200.f, RV - 250.f), RV + (D - Keep) / 2.5f);
		if (C < Cap)
		{
			Cap = C;
			Best = R;
		}
	};

	TArray<const ATrafficRoundaboutController*, TInlineAllocator<4>> Rings;
	Rings.Add(OuterCtrl);
	for (const ATrafficRoundaboutController* In : OuterCtrl->InnerRings)
	{
		Rings.Add(In);
	}
	for (const ATrafficRoundaboutController* RC : Rings)
	{
		if (!RC || !RC->RingLane || RC->RingLane == SplineActor || !RC->RingLane->Spline || !RC->RingLane->VehicleList)
		{
			continue;
		}
		const USplineComponent* OS = RC->RingLane->Spline;
		const float S = OS->GetDistanceAlongSplineAtSplineInputKey(OS->FindInputKeyClosestToWorldLocation(GetActorLocation()));
		AActor* Pred = nullptr;
		AActor* Succ = nullptr;
		RC->RingLane->VehicleList->GetNeighborsByDistance(S, Pred, Succ);
		Consider(Cast<ATrafficCar>(Succ));
		Consider(Cast<ATrafficCar>(Pred));
	}
	if (Best)
	{
		RbxYieldingTo = Best;
		if (Best != Prev)
		{
			++OuterCtrl->StatCourtesy;
		}
	}
	return Cap;
}

void ATrafficCar::RbxNoteRing()
{
	if (!GetWorld())
	{
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (RbxLastRing && RbxLastRing != SplineActor)
	{
		// Paso de un anillo a otro sin haber salido: solo deberia ocurrir por traspaso (interior -> exterior).
		if (!bRbxTransferred)
		{
			UE_LOG(LogTemp, Display, TEXT("GLORIETA_CAMBIO_ANILLO coche=%s de=%s a=%s controlador=%s cambio_carril=%d salida=%s"),
				*GetName(), *RbxNm(RbxLastRing), *RbxNm(SplineActor),
				*RbxNm(ActiveRoundaboutController ? ActiveRoundaboutController->RingLane : nullptr),
				static_cast<int32>(LaneChangeState), *RbxNm(DesiredRoundaboutExitRoad));
		}
		RbxResetPass();
	}
	RbxLastRing = SplineActor;
	bRbxTransferred = false;

	const ASplineRoad* CtrlRing = ActiveRoundaboutController ? ActiveRoundaboutController->RingLane : nullptr;
	const bool bNoExit = !DesiredRoundaboutExitRoad;
	const bool bWrongCtrl = CtrlRing != SplineActor;
	const bool bExitNotOnRing = !bNoExit && ActiveRoundaboutController && !ActiveRoundaboutController->OuterRing &&
		ActiveRoundaboutController->GetExitSForExitLane(DesiredRoundaboutExitRoad) < 0.f;
	if ((bNoExit || bWrongCtrl || bExitNotOnRing) && Now - RbxNoExitLogSec > 10.f)
	{
		RbxNoExitLogSec = Now;
		UE_LOG(LogTemp, Display, TEXT("GLORIETA_SIN_SALIDA coche=%s anillo=%s controlador=%s salida=%s motivo=%s"),
			*GetName(), *RbxNm(SplineActor), *RbxNm(CtrlRing), *RbxNm(DesiredRoundaboutExitRoad),
			bNoExit ? TEXT("sin salida elegida") : bWrongCtrl ? TEXT("el controlador es de otro anillo")
			: TEXT("la salida no esta en este anillo"));
	}
}

void ATrafficCar::RbxTrackPass(const ASplineRoad* Ring, float DistToExit, float Len, bool bTransfer)
{
	FRoundaboutPassLog& P = RbxPass;
	if (P.Ring != Ring || P.Exit != DesiredRoundaboutExitRoad)
	{
		RbxResetPass();
		P.Ring = Ring;
		P.Exit = DesiredRoundaboutExitRoad;
	}
	else if (P.PrevDist >= 0.f)
	{
		const bool bPassed = P.PrevDist < 0.3f * Len && DistToExit > 0.7f * Len;
		if (!bPassed)
		{
			P.MaxStep = FMath::Max(P.MaxStep, FMath::Abs(P.PrevDist - DistToExit));
		}
		else
		{
			const float Kmh = GetForwardSpeedCmps() * 0.036f;
			if (bTransfer)
			{
				UE_LOG(LogTemp, Display,
					TEXT("GLORIETA_TRASPASO_PERDIDO coche=%s anillo=%s exterior=%s salida=%s intentos=%d hueco_exterior=%d ")
					TEXT("hueco_medio=%d commit_fallo=%d cambio_carril=%d ventana=%.0f-%.0f cm paso_max=%.0f vel=%.0f km/h entro_por=%s"),
					*GetName(), *RbxNm(SplineActor), *RbxNm(Ring), *RbxNm(DesiredRoundaboutExitRoad), P.TrTries, P.TrOuterGap,
					P.TrMidGap, P.TrCommitFails, P.TrLaneChange, P.TrWinMin, P.TrWinMax, P.MaxStep, Kmh, *RbxNm(RbxEnteredFrom));
			}
			else
			{
				UE_LOG(LogTemp, Display,
					TEXT("GLORIETA_SALIDA_PERDIDA coche=%s anillo=%s salida=%s en_ventana=%d lejos=%d dist_min=%.0f cm ")
					TEXT("bloqueada=%d hueco_min=%.0f sin_reserva=%d commit_fallo=%d paso_max=%.0f vel=%.0f km/h"),
					*GetName(), *RbxNm(Ring), *RbxNm(DesiredRoundaboutExitRoad), P.WinFrames, P.FarFrames,
					P.MinWorldDist >= BIG_NUMBER ? -1.f : P.MinWorldDist, P.BlockedFrames,
					P.MinBlockGap >= BIG_NUMBER ? -1.f : P.MinBlockGap, P.NoResFrames, P.CommitFails, P.MaxStep, Kmh);
			}
			RbxResetPass();
			P.Ring = Ring;
			P.Exit = DesiredRoundaboutExitRoad;
		}
	}
	P.PrevDist = DistToExit;
}

void ATrafficCar::RbxNoteEnter(const ASplineRoad* From)
{
	RbxEnteredFrom = From;
	RbxEnterSec = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	RbxEnterOffCm = SplineActor && SplineActor->Spline
		? FVector::Dist2D(GetActorLocation(), SplineActor->Spline->FindLocationClosestToWorldLocation(GetActorLocation(), ESplineCoordinateSpace::World))
		: -1.f;
}

void ATrafficCar::RbxLogStuck(float StoppedSec, bool bSlow) const
{
	if (!SplineActor || !SplineActor->Spline || !GetWorld())
	{
		return;
	}
	const FVector Loc = GetActorLocation();
	const USplineComponent* RS = SplineActor->Spline;
	const float RingOff = FVector::Dist2D(Loc, RS->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World));
	const float MyS = GetCachedDistanceAlongSpline(RS);

	// Acceso de esta glorieta mas cercano (para ver si en realidad sigue en un acceso).
	const ASplineRoad* NearA = nullptr;
	float NearD = BIG_NUMBER;
	if (const ATrafficRoundaboutController* OuterC = ActiveRoundaboutController ? ActiveRoundaboutController->GetOuterController() : nullptr)
	{
		TArray<const ATrafficRoundaboutController*, TInlineAllocator<4>> Ctrls;
		Ctrls.Add(OuterC);
		for (const ATrafficRoundaboutController* In : OuterC->InnerRings) { if (In) { Ctrls.Add(In); } }
		for (const ATrafficRoundaboutController* C : Ctrls)
		{
			for (const FRoundaboutEntry& E : C->Entries)
			{
				if (!E.ApproachLane || !E.ApproachLane->Spline) { continue; }
				const float D = FVector::Dist2D(Loc, E.ApproachLane->Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World));
				if (D < NearD) { NearD = D; NearA = E.ApproachLane; }
			}
		}
	}

	float DistToExit = -1.f, ExitS = -1.f;
	if (!GetRoundaboutDistanceToDesiredExit(DistToExit, ExitS)) { DistToExit = -1.f; }

	const ATrafficCar* SB = SensorBlocker.Get();
	const ATrafficCar* NB = KinematicNoseBlocker.Get();
	auto Who = [](const ATrafficCar* C) -> FString
	{
		if (!C) { return TEXT("-"); }
		return FString::Printf(TEXT("%s[%s %.0fkmh estado=%d]"), *C->GetName(), *RbxNm(C->SplineActor), C->GetForwardSpeedCmps() * 0.036f,
			static_cast<int32>(C->RoundaboutDriveState));
	};
	const float Now = GetWorld()->GetTimeSeconds();
	const FTrafficCarDiagnostics& D = Diag;

	// Que tope manda: el menor de todos (si el minimo de crucero lo supera, "minimo").
	const TPair<const TCHAR*, float> Caps[] = {
		{TEXT("libre"), D.FreeKmh}, {TEXT("curva"), D.CurvatureKmh}, {TEXT("cruce"), D.IntersectionKmh},
		{TEXT("glorieta"), D.RoundaboutKmh}, {TEXT("obstaculo"), D.ObstacleKmh}, {TEXT("seguir"), D.FollowKmh},
		{TEXT("fin"), D.EndOfLaneKmh}, {TEXT("incorporacion"), D.MergeCapKmh}, {TEXT("vecino"), D.NeighborCapKmh},
		{TEXT("giro"), D.TurnCapKmh}, {TEXT("cortesia"), D.RbxCourtesyKmh}, {TEXT("sensor"), D.SensorKmh}};
	const TCHAR* Limit = TEXT("?");
	float LimitKmh = BIG_NUMBER;
	for (const TPair<const TCHAR*, float>& C : Caps)
	{
		if (C.Value < LimitKmh) { LimitKmh = C.Value; Limit = C.Key; }
	}
	if (D.MinKmh > LimitKmh + 0.5f && FCString::Strcmp(Limit, TEXT("sensor")) != 0) { Limit = TEXT("minimo"); }
	if (D.bCloseLeaderFullStop) { Limit = TEXT("lider_pegado"); }
	if (D.bPostTransitionCap) { Limit = TEXT("tras_cambio"); }

	UE_LOG(LogTemp, Display,
		TEXT("%s coche=%s kmh=%.1f limita=%s minimo=%.1f bruto=%.1f deseada=%.1f incorporacion=%.1f vecino=%.1f giro=%.1f sensor_kmh=%.1f tras_cambio=%d | ")
		TEXT("parado=%.0f s anillo=%s s=%.0f fuera_del_anillo=%.0f cm estado=%d salida=%s a %.0f cm | ")
		TEXT("entro_por=%s hace %.0f s a %.0f cm del anillo | acceso_cerca=%s a %.0f cm | ")
		TEXT("cinematico=%d morro=%s | sensor=%s a %.0f cm (me bloquea a mi: %d) | lider=%s a %.0f cm | ")
		TEXT("kmh obj=%.1f libre=%.1f curva=%.1f glorieta=%.1f obstaculo=%.1f seguir=%.1f fin=%.1f rama=%d freno=%.2f salida_temprana=%d"),
		bSlow ? TEXT("GLORIETA_LENTO") : TEXT("GLORIETA_ATASCO"), *GetName(), GetForwardSpeedCmps() * 0.036f, Limit,
		D.MinKmh, D.RawKmh, D.DesiredKmh, D.MergeCapKmh, D.NeighborCapKmh, D.TurnCapKmh, D.SensorKmh,
		D.bPostTransitionCap ? 1 : 0,
		StoppedSec, *RbxNm(SplineActor), MyS, RingOff, static_cast<int32>(RoundaboutDriveState),
		*RbxNm(DesiredRoundaboutExitRoad), DistToExit,
		*RbxNm(RbxEnteredFrom), RbxEnterSec >= 0.f ? Now - RbxEnterSec : -1.f, RbxEnterOffCm,
		*RbxNm(NearA), NearD >= BIG_NUMBER ? -1.f : NearD,
		bKinematicLOD ? 1 : 0, *Who(NB),
		*Who(SB), SB ? SensorGapCm : -1.f, SB && SB->SensorBlocker.Get() == this ? 1 : 0,
		*Who(VehicleLeader), D.bHasLeader ? D.LeaderGapCm : -1.f,
		D.TargetKmh, D.FreeKmh, D.CurvatureKmh, D.RoundaboutKmh, D.ObstacleKmh, D.FollowKmh, D.EndOfLaneKmh,
		static_cast<int32>(D.PedalPath), D.BrakeOut, D.bTickEarlyExit ? 1 : 0);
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
