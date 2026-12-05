// Incorporaciones: un solo modelo para todos los carriles que se pierden (carril de aceleracion largo, cuna corta o
// incorporacion en curva), como en los simuladores de trafico clasicos (Vissim, SUMO, Aimsun):
//
//  - Hueco aceptable segun la frenada que pide: a mi mismo para no echarme encima del de delante y al de detras para no
//    comerme. Lo que se acepta crece con la urgencia (lo que queda de carril o lo que llevo esperando).
//  - Ajuste de velocidad en marcha: si el hueco no esta a mi altura me quedo detras del de al lado; solo se para al final
//    del carril si no se ha podido entrar.
//  - Colaboracion: el de detras en el carril destino, si se lo pido y puede sin frenar fuerte, me deja hueco. Despues de
//    dejar entrar a uno no deja entrar a otro enseguida: con cola sale una cremallera.
//
// Los coches que cuentan son los del carril destino, los que vienen por los tramos que llevan a el, los que ya van por
// los tramos siguientes y los de otras incorporaciones al mismo destino (en su posicion equivalente).
//
// Consola: traffic.Merge.Nuevo 0 vuelve al modelo anterior (para comparar); traffic.Merge.Log 1 registra cada entrada.

#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "TrafficCarPrivate.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficMerge, Log, All);

static TAutoConsoleVariable<int32> CVarTrafficMergeNew(
	TEXT("traffic.Merge.Nuevo"), 1,
	TEXT("1: modelo de incorporaciones con hueco segun frenada, ajuste en marcha y colaboracion. 0: el anterior."), ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficMergeLog(
	TEXT("traffic.Merge.Log"), 0, TEXT("1: registra cada incorporacion (espera, huecos y frenada que provoca)."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficMergePrudence(
	TEXT("traffic.Merge.Prudencia"), 1.25f,
	TEXT("Margen de las incorporaciones: 1 = justo (hueco 2,5 m + 0,9 s; frena al de detras hasta 1,2-2,5 m/s2). Mas alto: huecos ")
	TEXT("mayores y menos frenada al de detras. Se cambia en marcha."), ECVF_Default);

int32 ATrafficCar::MergeCountTotal = 0;
int32 ATrafficCar::MergeCutCount = 0;
int32 ATrafficCar::CarHitCount = 0;
int32 ATrafficCar::WorldHitCount = 0;
double ATrafficCar::MergeWaitSum = 0.0;
float ATrafficCar::MergeWaitMax = 0.f;
FString ATrafficCar::MergeWaitMaxLane;
FString ATrafficCar::HitSummary;

namespace
{
	struct FMergeGeom
	{
		bool bValid = false;
		/** Va al lado del destino un buen tramo: se entra cambiando de carril. Si no, se entra al final (cuna, curva). */
		bool bParallel = false;
		/** Desde aqui ya va al lado del destino. */
		float StartS = 0.f;
		/** Hasta aqui se puede llegar sin pisar el otro carril. */
		float StopS = 0.f;
		/** S del destino a la altura de StopS. */
		float EntryTS = 0.f;
	};

	TMap<TWeakObjectPtr<const ASplineRoad>, FMergeGeom> GMergeGeom;
	TWeakObjectPtr<const UWorld> GMergeGeomWorld;

	const FMergeGeom& GetMergeGeom(const ASplineRoad* L)
	{
		static const FMergeGeom Invalid;
		if (!L)
		{
			return Invalid;
		}
		if (GMergeGeomWorld.Get() != L->GetWorld())
		{
			GMergeGeom.Reset();
			GMergeGeomWorld = L->GetWorld();
		}
		if (const FMergeGeom* Found = GMergeGeom.Find(L))
		{
			return *Found;
		}
		FMergeGeom& G = GMergeGeom.Add(L);
		const ASplineRoad* T = L->MergeTargetLane;
		if (!L->Spline || !T || !T->Spline)
		{
			return G;
		}
		const USplineComponent* A = L->Spline;
		const USplineComponent* B = T->Spline;
		const float Len = A->GetSplineLength();

		// Tramo final que va al lado del destino, en su mismo sentido y con el destino ya empezado.
		float Along = 0.f;
		for (float Back = 0.f; Back <= FMath::Min(Len, 30000.f); Back += 100.f)
		{
			const FVector P = A->GetLocationAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World);
			const float Key = B->FindInputKeyClosestToWorldLocation(P);
			const FVector Q = B->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
			const FVector DirA = A->GetDirectionAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World).GetSafeNormal2D();
			const FVector DirB = B->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).GetSafeNormal2D();
			if (FVector::Dist2D(P, Q) > 600.0 || FVector::DotProduct(DirA, DirB) < 0.93 || FMath::Abs(P.Z - Q.Z) > 300.0
				|| B->GetDistanceAlongSplineAtSplineInputKey(Key) < 150.f)
			{
				break;
			}
			Along = Back;
		}

		// Punto de espera: donde los dos carriles aun no se pisan (a 3 m o mas) y el destino ya ha empezado.
		G.StopS = Len;
		for (float Back = 0.f; Back <= FMath::Min(Len - 300.f, 6000.f); Back += 50.f)
		{
			const FVector P = A->GetLocationAtDistanceAlongSpline(Len - Back, ESplineCoordinateSpace::World);
			if (B->GetDistanceAlongSplineAtSplineInputKey(B->FindInputKeyClosestToWorldLocation(P)) < 150.f && Back > 0.f)
			{
				break;
			}
			G.StopS = Len - Back;
			if (FVector::Dist2D(P, B->FindLocationClosestToWorldLocation(P, ESplineCoordinateSpace::World)) >= 300.0)
			{
				break;
			}
		}
		G.StartS = FMath::Clamp(Len - Along, 0.f, G.StopS);
		G.bParallel = Along >= 4000.f;
		const FVector StopP = A->GetLocationAtDistanceAlongSpline(G.StopS, ESplineCoordinateSpace::World);
		G.EntryTS = B->GetDistanceAlongSplineAtSplineInputKey(B->FindInputKeyClosestToWorldLocation(StopP));
		G.bValid = true;
		return G;
	}
}

bool ATrafficCar::IsNewMergeModel()
{
	return CVarTrafficMergeNew.GetValueOnGameThread() != 0;
}

void ATrafficCar::ResetMergeStats()
{
	MergeCountTotal = MergeCutCount = CarHitCount = WorldHitCount = 0;
	MergeWaitSum = 0.0;
	MergeWaitMax = 0.f;
	MergeWaitMaxLane.Reset();
	HitSummary.Reset();
	GMergeGeom.Reset();
}

bool ATrafficCar::IsMergeParallelLane(const ASplineRoad* Lane, float* OutStopS)
{
	const FMergeGeom& G = GetMergeGeom(Lane);
	if (OutStopS)
	{
		*OutStopS = G.StopS;
	}
	return G.bValid && G.bParallel;
}

float ATrafficCar::MergeVirtualS(const ASplineRoad* Lane, bool& bOutAlongside) const
{
	bOutAlongside = false;
	const FMergeGeom& G = GetMergeGeom(Lane);
	const ASplineRoad* T = Lane ? Lane->MergeTargetLane : nullptr;
	if (!G.bValid || !T || !T->Spline || !Lane->Spline)
	{
		return -BIG_NUMBER;
	}
	const float SL = GetCachedDistanceAlongSpline(Lane->Spline);
	// Pasado el punto de espera tambien se usa su sitio real en el destino. Antes se quedaba congelado en EntryTS: un coche
	// ya metido 18 m en la cuna veia "delante" a los del destino que tenia detras y no entraba nunca (Eje33D_M1 -> M0_M3b,
	// 2026-12-05: coche parado a 28 m de 40, cola de 150 coches hasta el tunel de Eje31D_T3).
	if (SL >= G.StartS)
	{
		const float ST = GetCachedDistanceAlongSpline(T->Spline);
		const FVector OnT = T->Spline->GetLocationAtDistanceAlongSpline(ST, ESplineCoordinateSpace::World);
		if (FVector::DistSquared2D(OnT, GetActorLocation()) < FMath::Square(650.0))
		{
			bOutAlongside = SL <= G.StopS + 100.f;
			return ST;
		}
	}
	// Aun no va al lado: donde estaria en el destino si siguiera a la misma distancia del punto de entrada.
	return G.EntryTS - FMath::Max(0.f, G.StopS - SL);
}

void ATrafficCar::FindMergeNeighbors(const ASplineRoad* T, float SV, FMergeNeighbor& OutLead, FMergeNeighbor& OutLag) const
{
	OutLead = FMergeNeighbor();
	OutLag = FMergeNeighbor();
	UTrafficVehicleRegistrySubsystem* Registry = GetRegistry();
	if (!Registry || !T || !T->Spline)
	{
		return;
	}
	const float TLen = T->Spline->GetSplineLength();
	const FVector Center = T->Spline->GetLocationAtDistanceAlongSpline(FMath::Clamp(SV, 0.f, TLen), ESplineCoordinateSpace::World);
	TArray<ATrafficCar*> Near;
	Registry->QueryCarsInRadius(Center, 16000.f, Near);
	const float MyHalf = 0.5f * VehicleLengthCm;
	for (const ATrafficCar* O : Near)
	{
		if (!O || O == this || !O->IsPoolActive() || !O->SplineActor || !O->SplineActor->Spline)
		{
			continue;
		}
		const ASplineRoad* L = O->SplineActor;
		if (L == SplineActor)
		{
			continue;   // los de mi carril los lleva el seguimiento normal
		}
		float OV = 0.f;
		bool bFound = false;
		if (L == T || (O->LaneChangeState == ELaneChangeState::Changing && O->PendingTargetLane == T))
		{
			OV = O->GetCachedDistanceAlongSpline(T->Spline);
			bFound = true;
		}
		else if (L->bIsForcedMergeLane && L->MergeTargetLane == T)
		{
			bool bAlong = false;
			OV = O->MergeVirtualS(L, bAlong);
			bFound = OV > -BIG_NUMBER * 0.5f;
		}
		else if (T->NextRoads.Contains(L))
		{
			OV = TLen + O->GetCachedDistanceAlongSpline(L->Spline);
			bFound = true;
		}
		else
		{
			// Viene por los tramos que llevan al destino (hasta 3 tramos, 150 m).
			float D = L->Spline->GetSplineLength() - O->GetCachedDistanceAlongSpline(L->Spline);
			const ASplineRoad* Cur = L;
			for (int32 Hop = 0; Hop < 3 && D < 15000.f; ++Hop)
			{
				if (Cur->NextRoads.Contains(T))
				{
					OV = -D;
					bFound = true;
					break;
				}
				const ASplineRoad* Nx = Cur->NextRoads.Num() == 1 ? Cur->NextRoads[0] : nullptr;
				if (!Nx || !Nx->Spline || Nx->bIsRoundaboutRing)
				{
					break;
				}
				Cur = Nx;
				D += Cur->Spline->GetSplineLength();
			}
		}
		if (!bFound)
		{
			continue;
		}
		const float OHalf = 0.5f * O->VehicleLengthCm;
		const float V = FMath::Max(0.f, O->GetForwardSpeedCmps());
		if (OV >= SV)
		{
			const float Gap = (OV - OHalf - O->TrailerRearExtraCm) - (SV + MyHalf);
			if (!OutLead.Car || Gap < OutLead.GapCm)
			{
				OutLead = { O, Gap, V };
			}
		}
		else
		{
			const float Gap = (SV - MyHalf - TrailerRearExtraCm) - (OV + OHalf);
			if (!OutLag.Car || Gap < OutLag.GapCm)
			{
				OutLag = { O, Gap, V };
			}
		}
	}
}

bool ATrafficCar::IsMergeGapAcceptable(const FMergeNeighbor& Lead, const FMergeNeighbor& Lag, float V, float U, bool bLagCooperating) const
{
	// Prudencia (traffic.Merge.Prudencia): agranda huecos y reduce la frenada que se acepta provocar.
	const float P = FMath::Clamp(CVarTrafficMergePrudence.GetValueOnGameThread(), 0.5f, 3.f);
	// Hueco minimo y tiempo de seguimiento: de lo normal a lo justo segun la urgencia.
	const float S0 = FMath::Lerp(250.f, 150.f, U) * P;
	const float Th = FMath::Lerp(0.9f, 0.35f, U) * P;
	// Frenada que acepto hacer yo y la que acepto provocar al de detras (cm/s2). Si colabora, ya esta frenando.
	const float BOwn = FMath::Lerp(200.f, 450.f, U) / P;
	const float BLag = (bLagCooperating ? 300.f : FMath::Lerp(120.f, 250.f, U)) / P;
	// Lo que acelero al entrar: el de detras no tiene que frenar hasta mi velocidad de ahora.
	const float MyAccel = 150.f / P;
	if (Lead.Car)
	{
		if (Lead.GapCm < S0 + Th * 0.5f * V)
		{
			return false;
		}
		const float Dv = V - Lead.SpeedCmps;
		if (Dv > 0.f && Dv * Dv / (2.f * FMath::Max(Lead.GapCm - S0, 1.f)) > BOwn)
		{
			return false;
		}
	}
	if (Lag.Car)
	{
		if (Lag.GapCm < S0 + Th * Lag.SpeedCmps)
		{
			return false;
		}
		const float Dv = Lag.SpeedCmps - V;
		if (Dv > 0.f && Dv * Dv / (2.f * FMath::Max(Lag.GapCm - S0, 1.f)) - MyAccel > BLag)
		{
			return false;
		}
	}
	return true;
}

void ATrafficCar::UpdateMerge(float DeltaTime)
{
	ASplineRoad* L = SplineActor;
	ASplineRoad* T = L ? L->MergeTargetLane : nullptr;
	UWorld* W = GetWorld();
	if (!L || !T || !L->Spline || !T->Spline || !W)
	{
		return;
	}
	if (LaneChangeState == ELaneChangeState::Changing)
	{
		return;
	}
	const FMergeGeom& G = GetMergeGeom(L);
	if (!G.bValid)
	{
		return;
	}
	const double Now = W->GetTimeSeconds();
	const float SL = GetCachedDistanceAlongSpline(L->Spline);
	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	const float ToStop = G.StopS - SL;

	// Espera: parado o casi cerca del punto de entrada.
	if (V < 150.f && ToStop < 3000.f)
	{
		if (MergeWaitStartSec < 0.0) { MergeWaitStartSec = Now; }
	}
	else if (V > 500.f && MergeWaitStartSec >= 0.0 && ToStop > 3000.f)
	{
		MergeWaitStartSec = -1.0;
	}

	if (MergeCheckSec >= 0.0 && Now >= MergeCheckSec && Now - MergeCheckSec < 0.1)
	{
		return;
	}
	MergeCheckSec = Now;

	bool bAlong = false;
	const float SV = MergeVirtualS(L, bAlong);
	// Zona de decision: en un carril de aceleracion desde que va al lado; en una cuna, los ultimos 60 m.
	const bool bInZone = G.bParallel ? (bAlong || ToStop < 500.f) : ToStop < 6000.f;
	if (!bInZone)
	{
		bMergeGapOk = false;
		MergeCapCmps = BIG_NUMBER;
		MergeUrgency = 0.f;
		if (LaneChangeState == ELaneChangeState::WaitingMerge) { LaneChangeState = ELaneChangeState::None; }
		return;
	}

	const float UDist = G.bParallel ? 1.f - FMath::Clamp(ToStop / FMath::Max(G.StopS - G.StartS, 1500.f), 0.f, 1.f) : 0.f;
	const float UWait = MergeWaitStartSec < 0.0 ? 0.f : FMath::Clamp((float)(Now - MergeWaitStartSec - 2.0) / 15.f, 0.f, 1.f);
	MergeUrgency = FMath::Max(UDist, UWait);

	FMergeNeighbor Lead, Lag;
	FindMergeNeighbors(T, SV, Lead, Lag);
	const bool bLagCoop = Lag.Car && Lag.Car->MergeCoopFor.Get() == this && Now < Lag.Car->MergeCoopUntil;
	// Ya pasado el punto de espera, el coche esta medio metido en el destino (cuna en que los carriles se juntan): el de
	// detras no puede adelantarle y se para detras. Esperar a que haya hueco detras era un bloqueo mutuo (Eje33D_M1 ->
	// M0_M3b, 2026-12-04: 96 coches de cola en el tunel). Si el de detras va despacio, manda el que ya esta dentro.
	const bool bPastStop = !G.bParallel && ToStop < -100.f;
	const bool bLagYields = bPastStop && Lag.Car && Lag.SpeedCmps < 300.f && Lag.GapCm > -VehicleLengthCm;
	bMergeGapOk = IsMergeGapAcceptable(Lead, bLagYields ? FMergeNeighbor() : Lag, V, MergeUrgency, bLagCoop);
	MergeLeadGapCm = Lead.Car ? Lead.GapCm : -1.f;
	MergeLagGapCm = Lag.Car ? Lag.GapCm : -1.f;

	if (bMergeGapOk)
	{
		const float ST = GetCachedDistanceAlongSpline(T->Spline);
		const float TLen = T->Spline->GetSplineLength();
		bool bDone = false;
		if (bAlong && SL >= G.StartS)
		{
			bDone = CommitLaneChange(T, FMath::Min(ST + FMath::Max(300.f, V * 0.6f), TLen), true);
		}
		if (!bDone && ToStop < 500.f && ST > 100.f)
		{
			bDone = CommitRoadTransitionExplicitS(T, FMath::Min(ST + 200.f, TLen));
		}
		if (bDone)
		{
			OnMergeDone(L, Lag, Now);
			return;
		}
	}

	LaneChangeState = ELaneChangeState::WaitingMerge;
	NotifyLaneActivity();

	// Ajuste en marcha: si el de delante en el destino esta a mi altura, quedarse detras de el.
	MergeCapCmps = BIG_NUMBER;
	if (!bMergeGapOk && bAlong && Lead.Car && Lead.GapCm < 0.5f * VehicleLengthCm)
	{
		MergeCapCmps = FMath::Max(0.f, Lead.SpeedCmps - 150.f);
	}

	// Pedir paso al de detras: solo si puede dejarlo sin frenar fuerte. En una cuna, con cola o despues de esperar.
	if (!bMergeGapOk && Lag.Car && !Lag.Car->IsPlayerControlled())
	{
		ATrafficCar* LC = const_cast<ATrafficCar*>(Lag.Car);
		const bool bBusy = LC->MergeCoopFor.IsValid() && LC->MergeCoopFor.Get() != this && Now < LC->MergeCoopUntil;
		const bool bBlocked = Now < LC->MergeCoopBlockUntil;
		const float Room = Lag.GapCm - 200.f;
		const float Dv = FMath::Max(0.f, Lag.SpeedCmps - V);
		const float BNeed = Room > 0.f ? Dv * Dv / (2.f * Room) : (Lag.SpeedCmps < 100.f && Lag.GapCm > -50.f ? 0.f : BIG_NUMBER);
		const bool bWorth = G.bParallel
			? (bAlong || ToStop < 500.f)
			: (ToStop < 2500.f && (Lag.SpeedCmps < KmhToCmps(30.f) || MergeUrgency > 0.4f));
		if (!bBusy && !bBlocked && bWorth && BNeed < 300.f)
		{
			if (LC->MergeCoopFor.Get() != this)
			{
				LC->MergeCoopStartSec = Now;
			}
			LC->MergeCoopFor = this;
			LC->MergeCoopUntil = Now + 0.4;
			LC->MergeCoopGapCm = Lag.GapCm;
			LC->MergeCoopSpeedCmps = V;
		}
	}
}

void ATrafficCar::OnMergeDone(const ASplineRoad* FromLane, const FMergeNeighbor& Lag, double Now)
{
	const float Wait = MergeWaitStartSec >= 0.0 ? (float)(Now - MergeWaitStartSec) : 0.f;
	++MergeCountTotal;
	MergeWaitSum += Wait;
#if WITH_EDITOR
	const FString LaneName = FromLane ? FromLane->GetActorLabel() : FString();
#else
	const FString LaneName = GetNameSafe(FromLane);
#endif
	if (Wait > MergeWaitMax)
	{
		MergeWaitMax = Wait;
		MergeWaitMaxLane = LaneName;
	}
	if (CVarTrafficMergeLog.GetValueOnGameThread() != 0)
	{
		UE_LOG(LogTrafficMerge, Display, TEXT("INCORPORA %s %s espera=%.1f v=%.0f urg=%.2f delante=%.0f detras=%.0f (v %.0f) colabora=%d"),
			*GetName().Replace(TEXT("BP_TrafficCar_"), TEXT("")), *LaneName, Wait, GetForwardSpeedKmh(), MergeUrgency,
			MergeLeadGapCm, MergeLagGapCm, Lag.Car ? Lag.SpeedCmps * 0.036f : -1.f,
			Lag.Car && Lag.Car->MergeCoopFor.Get() == this ? 1 : 0);
	}
	if (ATrafficCar* LC = const_cast<ATrafficCar*>(Lag.Car))
	{
		if (LC->MergeCoopFor.Get() == this)
		{
			LC->MergeCoopFor.Reset();
		}
		// Ya ha dejado entrar a uno: el siguiente, despues de el (cremallera).
		LC->MergeCoopBlockUntil = Now + 6.0;
		MergeCutLag = LC;
		MergeCutT0 = MergeCutPrevT = Now;
		MergeCutPrevV = Lag.SpeedCmps;
		MergeCutMaxDecel = 0.f;
		MergeCutLane = LaneName;
	}
	MergeWaitStartSec = -1.0;
	MergeCheckSec = -1.0;
	bMergeGapOk = false;
	MergeCapCmps = BIG_NUMBER;
}

void ATrafficCar::TickMergeDiagnostics()
{
	const ATrafficCar* LC = MergeCutLag.Get();
	if (!LC || !GetWorld())
	{
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	if (Now - MergeCutPrevT >= 0.25)
	{
		const float V = FMath::Max(0.f, LC->GetForwardSpeedCmps());
		MergeCutMaxDecel = FMath::Max(MergeCutMaxDecel, (MergeCutPrevV - V) / (float)(Now - MergeCutPrevT));
		MergeCutPrevV = V;
		MergeCutPrevT = Now;
	}
	if (Now - MergeCutT0 > 3.0)
	{
		// Mas de 4,5 m/s2 al de detras: la incorporacion le ha cortado el paso.
		if (MergeCutMaxDecel > 450.f)
		{
			++MergeCutCount;
			UE_LOG(LogTrafficMerge, Display, TEXT("CORTE %s en %s: el de detras (%s) frena %.1f m/s2"),
				*GetName().Replace(TEXT("BP_TrafficCar_"), TEXT("")), *MergeCutLane,
				*LC->GetName().Replace(TEXT("BP_TrafficCar_"), TEXT("")), MergeCutMaxDecel / 100.f);
		}
		MergeCutLag.Reset();
	}
}

float ATrafficCar::ComputeMergeCapCmps() const
{
	if (!IsNewMergeModel() || !SplineActor || !SplineActor->bIsForcedMergeLane || LaneChangeState == ELaneChangeState::Changing)
	{
		return BIG_NUMBER;
	}
	return MergeCapCmps;
}

float ATrafficCar::ComputeMergeCoopCapCmps() const
{
	const ATrafficCar* M = MergeCoopFor.Get();
	const UWorld* W = GetWorld();
	if (!M || !W || W->GetTimeSeconds() > MergeCoopUntil || !M->IsPoolActive())
	{
		return BIG_NUMBER;
	}
	const double Now = W->GetTimeSeconds();
	// No para la via indefinidamente por uno que no acaba de entrar.
	if (Now - MergeCoopStartSec > 12.0)
	{
		MergeCoopBlockUntil = Now + 5.0;
		MergeCoopFor.Reset();
		return BIG_NUMBER;
	}
	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	// Dejarle delante un hueco de seguimiento normal: ir algo mas despacio que el hasta tenerlo.
	const float Want = 250.f + 0.8f * V;
	return FMath::Max(0.f, MergeCoopSpeedCmps + (MergeCoopGapCm - Want) / 1.2f);
}

void ATrafficCar::NotifyHit(UPrimitiveComponent* MyComp, AActor* Other, UPrimitiveComponent* OtherComp, bool bSelfMoved,
	FVector HitLocation, FVector HitNormal, FVector NormalImpulse, const FHitResult& Hit)
{
	Super::NotifyHit(MyComp, Other, OtherComp, bSelfMoved, HitLocation, HitNormal, NormalImpulse, Hit);
	const UWorld* W = GetWorld();
	if (!W || !bPoolActive || !Other)
	{
		return;
	}
	const double Now = W->GetTimeSeconds();
	if (ATrafficCar* OtherCar = Cast<ATrafficCar>(Other))
	{
		// Una vez por pareja y segundo (el roce da un golpe por frame), y solo lo cuenta uno de los dos.
		if (OtherCar < this || (LastHitCar.Get() == OtherCar && Now - LastHitSec < 1.0))
		{
			return;
		}
		LastHitCar = OtherCar;
		LastHitSec = Now;
		++CarHitCount;
		if (HitSummary.Len() < 400)
		{
			HitSummary += FString::Printf(TEXT(" %s/%s"), *GetNameSafe(SplineActor), *GetNameSafe(OtherCar->SplineActor));
		}
		return;
	}
	// Paredes y barreras: golpes laterales o de frente con algo de fuerza (no el suelo).
	if (FMath::Abs(HitNormal.Z) < 0.5f && NormalImpulse.Size() > 2.0e5f && Now - LastWorldHitSec > 1.0)
	{
		LastWorldHitSec = Now;
		++WorldHitCount;
		if (HitSummary.Len() < 400)
		{
			HitSummary += FString::Printf(TEXT(" %s#%s"), *GetNameSafe(SplineActor), *GetNameSafe(Other));
		}
	}
}
