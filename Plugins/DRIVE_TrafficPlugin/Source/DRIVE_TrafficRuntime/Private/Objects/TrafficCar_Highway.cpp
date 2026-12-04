// Cambios de carril con normas de autovia (Reglamento General de Circulacion):
//  - circular por el carril de la derecha y usar los demas para adelantar; volver a la derecha de uno en uno en
//    cuanto se pueda sin obligar a frenar al adelantado (arts. 31-32, 85);
//  - adelantar por la izquierda; no por la derecha, salvo circulacion en paralelo por densidad (art. 82.2);
//  - senalizar con antelacion: el intermitente va unos segundos antes del movimiento lateral (art. 109);
//  - facilitar la incorporacion de quien entra por el carril de aceleracion (art. 72);
//  - camiones y furgonetas grandes fuera del carril de mas a la izquierda en vias de 3 o mas carriles.
// La decision es MOBIL (Kesting, Treiber y Helbing, 2007) con la variante europea: sesgo hacia la derecha y, por
// encima de ~60 km/h, el coche del carril izquierdo cuenta como lider (no se le pasa por la derecha). Las
// aceleraciones se evaluan con el IDM de cada conductor. La maniobra la ejecuta CommitLaneChange como siempre.

#include "Objects/TrafficCar.h"
#include "ProfilingDebugging/CsvProfiler.h"
CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);
#include "Objects/SplineRoad.h"
#include "Components/VehicleListComponent.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "TrafficCarPrivate.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

using namespace TrafficCarPrivate;

static TAutoConsoleVariable<int32> CVarHighwayLog(
	TEXT("traffic.Highway.Log"), 0,
	TEXT("1 = registra en el log cada decision de cambio de carril en autovia (MOBIL, huecos, motivo). Tambien -TrafficHighwayLog."));

namespace
{
	struct FHwNeighbor
	{
		AActor* Car = nullptr;
		float GapCm = BIG_NUMBER;   // parachoques a parachoques; < 0 = solapado con el hueco
		float SpeedCmps = 0.f;
	};

	float LaneLimitAt(const ASplineRoad* Lane, float S, float Fallback)
	{
		return (Lane && Lane->bOverrideSpeedLimit) ? Lane->GetSpeedLimitAtDistance(S) : Fallback;
	}

	// Coches inmediatamente delante y detras de un hueco [CenterS - Half, CenterS + Half] en un carril, sin contar Self.
	// El de delante es el primero cuyo centro esta por delante de CenterS (puede solapar: hueco negativo).
	void FindNeighbors(const ASplineRoad* Lane, const AActor* Self, float CenterS, float HalfLenCm,
		FHwNeighbor& Front, FHwNeighbor& Back)
	{
		Front = FHwNeighbor();
		Back = FHwNeighbor();
		UVehicleListComponent* List = Lane ? Lane->VehicleList : nullptr;
		if (!List || !Lane->Spline)
		{
			return;
		}

		AActor* Pred = nullptr;
		AActor* Succ = nullptr;
		List->GetNeighborsByDistance(CenterS, Pred, Succ);

		// El propio coche figura en su carril con la S de la lista, que no coincide exactamente con la proyeccion.
		float SelfRear = 0.f, SelfFront = 0.f;
		if ((Succ == Self || Pred == Self) && List->GetVehicleBounds(const_cast<AActor*>(Self), SelfRear, SelfFront))
		{
			AActor* Dummy = nullptr;
			if (Succ == Self)
			{
				List->GetNeighborsByDistance(SelfFront + 2.f, Dummy, Succ);
			}
			if (Pred == Self)
			{
				List->GetNeighborsByDistance(SelfRear - 2.f, Pred, Dummy);
			}
		}

		const float Len = Lane->Spline->GetSplineLength();
		const bool bLoop = List->bLoopLane;
		auto Fwd = [&](float From, float To)
		{
			float D = To - From;
			if (bLoop && D < -0.5f * Len)
			{
				D += Len;
			}
			if (bLoop && D > 0.5f * Len)
			{
				D -= Len;
			}
			return D;
		};

		float R = 0.f, F = 0.f;
		if (Succ && Succ != Self && List->GetVehicleBounds(Succ, R, F))
		{
			Front.Car = Succ;
			Front.GapCm = Fwd(CenterS + HalfLenCm, R);
			Front.SpeedCmps = ProjectedSpeedOnSpline(Lane->Spline, FMath::Clamp(R, 0.f, Len), Succ->GetVelocity());
		}
		if (Pred && Pred != Self && List->GetVehicleBounds(Pred, R, F))
		{
			Back.Car = Pred;
			// Con remolque, mi parte trasera esta mas atras que medio camion.
			const ATrafficCar* SelfCar = Cast<ATrafficCar>(Self);
			Back.GapCm = Fwd(F, CenterS - HalfLenCm - (SelfCar ? SelfCar->TrailerRearExtraCm : 0.f));
			Back.SpeedCmps = ProjectedSpeedOnSpline(Lane->Spline, FMath::Clamp(F, 0.f, Len), Pred->GetVelocity());
		}

		// Sin nadie delante en este tramo: el primero del siguiente (los carriles de autovia van por tramos).
		if (!Front.Car && !bLoop && Lane->NextRoads.Num() == 1)
		{
			const ASplineRoad* Next = Lane->NextRoads[0];
			if (Next && Next->VehicleList && Next->Spline)
			{
				AActor* P2 = nullptr;
				AActor* S2 = nullptr;
				Next->VehicleList->GetNeighborsByDistance(-1.f, P2, S2);
				if (S2 && S2 != Self && Next->VehicleList->GetVehicleBounds(S2, R, F))
				{
					Front.Car = S2;
					Front.GapCm = (Len - (CenterS + HalfLenCm)) + R;
					Front.SpeedCmps = ProjectedSpeedOnSpline(Next->Spline, FMath::Clamp(R, 0.f, Next->Spline->GetSplineLength()), S2->GetVelocity());
				}
			}
		}
	}

	float SpeedOf(const AActor* A)
	{
		return A ? FMath::Max(0.f, FVector::DotProduct(A->GetVelocity(), A->GetActorForwardVector())) : 0.f;
	}

	// Caracter del conductor (z ~ N(0,1)) a 0..1.
	float Decisive01(float Z)
	{
		return FMath::Clamp((Z + 2.f) / 4.f, 0.f, 1.f);
	}
}

bool ATrafficCar::IsOnHighwayRules() const
{
	const ASplineRoad* Lane = SplineActor;
	if (!Lane || !Lane->Spline || !Lane->VehicleList)
	{
		return false;
	}
	if (!Lane->LeftParallel && !Lane->RightParallel)
	{
		return false;
	}
	if (Lane->bIsForcedMergeLane || Lane->bIsIntersectionApproach || Lane->bIsIntersectionExit ||
		Lane->bIsRoundaboutApproach || Lane->bIsRoundaboutRing || Lane->bIsRoundaboutExit)
	{
		return false;
	}
	return GetCurrentLaneSpeedLimitKmh() >= HighwayRulesMinLimitKmh;
}

bool ATrafficCar::IsHighwayLaneAllowed(const ASplineRoad* Lane) const
{
	if (!Lane || !Lane->Spline || !Lane->VehicleList || Lane->bIsForcedMergeLane || !IsLaneAlongside(Lane))
	{
		return false;
	}
	// Pesados: no por el carril de mas a la izquierda si hay 3 o mas.
	if (IsHeavyVehicle() && !Lane->LeftParallel && Lane->RightParallel && Lane->RightParallel->RightParallel &&
		!Lane->RightParallel->RightParallel->bIsForcedMergeLane)
	{
		return false;
	}
	return true;
}

float ATrafficCar::HighwayIdmAccelCmps2(float VCmps, float GapCm, float LeaderVCmps, float LaneLimitKmh) const
{
	const float V0 = KmhToCmps(FMath::Max(10.f, FMath::Min(LaneLimitKmh * GetDriverSpeedVsLimit(), MaxSpeedKmh)));
	const float A = FMath::Max(50.f, IDM_MaxAccelCmps2);
	const float B = FMath::Max(50.f, IDM_ComfortableDecelCmps2);
	const float T = FMath::Max(0.6f, GetUrbanAdjustedTimeHeadwaySec(LaneLimitKmh) * FMath::Clamp(DriverHeadwayFactor, 0.75f, 2.2f));
	const float S0 = FMath::Clamp(IDM_MinGapCm, 200.f, 400.f);
	const float V = FMath::Max(0.f, VCmps);

	float Acc = A * (1.f - FMath::Pow(V / V0, 4.f));
	if (GapCm < 0.5f * BIG_NUMBER)
	{
		const float Dv = V - LeaderVCmps;
		const float SStar = S0 + FMath::Max(0.f, V * T + V * Dv / (2.f * FMath::Sqrt(A * B)));
		Acc -= A * FMath::Square(SStar / FMath::Max(50.f, GapCm));
	}
	return FMath::Max(Acc, -900.f);
}

const ASplineRoad* ATrafficCar::FindMergeFeederInto(const ASplineRoad* Lane) const
{
	if (Lane == HighwayFeederCacheLane)
	{
		return HighwayFeederCache;
	}
	HighwayFeederCacheLane = Lane;
	HighwayFeederCache = nullptr;

	const UGameInstance* GI = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	const URoadNetworkSubsystem* Net = GI ? GI->GetSubsystem<URoadNetworkSubsystem>() : nullptr;
	if (!Net || !Lane)
	{
		return nullptr;
	}
	for (const TWeakObjectPtr<ASplineRoad>& W : Net->GetRegisteredLanes())
	{
		const ASplineRoad* R = W.Get();
		if (R && R->bIsForcedMergeLane && R->MergeTargetLane == Lane)
		{
			HighwayFeederCache = R;
			break;
		}
	}
	return HighwayFeederCache;
}

bool ATrafficCar::HasMergingCarAlongside(const ASplineRoad* Feeder) const
{
	if (!Feeder || !Feeder->Spline || !Feeder->VehicleList)
	{
		return false;
	}
	// Mi posicion sobre el carril de aceleracion; si estoy lejos de el (antes de que empiece) no hay nada que facilitar
	// salvo que este a menos de ~6 s.
	const FVector Me = GetActorLocation();
	const float Key = Feeder->Spline->FindInputKeyClosestToWorldLocation(Me);
	const float S = Feeder->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
	const FVector P = Feeder->Spline->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
	const float Ahead = FMath::Max(1500.f, GetForwardSpeedCmps() * 6.f);
	if (FVector::Dist2D(Me, P) > Ahead)
	{
		return false;
	}

	// Alguien en el carril de aceleracion entre ~40 m por detras y ~120 m por delante de mi.
	AActor* Pred = nullptr;
	AActor* Succ = nullptr;
	Feeder->VehicleList->GetNeighborsByDistance(S, Pred, Succ);
	for (AActor* A : { Pred, Succ })
	{
		float D = 0.f;
		if (A && A != this && Feeder->VehicleList->GetDistanceOf(A, D))
		{
			const float Rel = D - S;
			if (Rel > -4000.f && Rel < 12000.f)
			{
				return true;
			}
		}
	}
	return false;
}

bool ATrafficCar::EvaluateHighwayLaneChange(const ASplineRoad* Target, float& OutIncentiveCmps2, bool& bOutSafe, bool* bOutCanSignal) const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, EvaluateHighwayLaneChange);
	OutIncentiveCmps2 = -BIG_NUMBER;
	bOutSafe = false;
	if (bOutCanSignal)
	{
		*bOutCanSignal = false;
	}

	const ASplineRoad* Cur = SplineActor;
	if (!Cur || !Cur->Spline || !Target || !Target->Spline || !Target->VehicleList)
	{
		return false;
	}

	const bool bToLeft = (Target == Cur->LeftParallel);
	const float Half = 0.5f * VehicleLengthCm;
	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	const float SCur = GetCachedDistanceAlongSpline(Cur->Spline);
	const float STgt = GetCachedDistanceAlongSpline(Target->Spline);
	const float LimitKmh = LaneLimitAt(Cur, SCur, GetCurrentLaneSpeedLimitKmh());
	const float VCrit = KmhToCmps(NoRightOvertakeMinKmh);

	FHwNeighbor CF, CB, TF, TB;
	FindNeighbors(Cur, this, SCur, Half, CF, CB);
	FindNeighbors(Target, this, STgt, Half, TF, TB);

	// Alguien en paralelo en el carril destino: ni se plantea.
	if ((TF.Car && TF.GapCm < 0.f) || (TB.Car && TB.GapCm < 0.f))
	{
		return false;
	}

	auto Idm = [&](const AActor* Who, float VWho, float Gap, float VLead)
	{
		const ATrafficCar* C = Cast<ATrafficCar>(Who);
		return (C ? C : this)->HighwayIdmAccelCmps2(VWho, Gap, VLead, LimitKmh);
	};

	// Lider actual: el del carril (o el primero del tramo siguiente).
	float CurLeaderGap = CF.Car ? CF.GapCm : BIG_NUMBER;
	float CurLeaderV = CF.Car ? CF.SpeedCmps : 0.f;

	float AccNow = Idm(this, V, CurLeaderGap, CurLeaderV);
	float AccNew = Idm(this, V, TF.Car ? TF.GapCm : BIG_NUMBER, TF.SpeedCmps);

	// Variante europea: a mas de ~60 km/h el coche del carril izquierdo tambien limita (no se le pasa por la derecha).
	if (V > VCrit)
	{
		if (bToLeft)
		{
			if (TF.Car && TF.SpeedCmps > VCrit)
			{
				AccNow = FMath::Min(AccNow, AccNew);
			}
		}
		else if (CF.Car && CF.SpeedCmps > VCrit)
		{
			AccNew = FMath::Min(AccNew, AccNow);
		}
	}

	// Nuevo seguidor (detras en el destino) y seguidor actual.
	float DeltaNew = 0.f;
	float AccNewFollowerAfter = 0.f;
	if (TB.Car)
	{
		const float GapToTF = TF.Car ? TB.GapCm + VehicleLengthCm + TrailerRearExtraCm + TF.GapCm : BIG_NUMBER;
		const float Before = Idm(TB.Car, TB.SpeedCmps, GapToTF, TF.SpeedCmps);
		AccNewFollowerAfter = Idm(TB.Car, TB.SpeedCmps, TB.GapCm, V);
		DeltaNew = AccNewFollowerAfter - Before;
	}
	float DeltaOld = 0.f;
	if (CB.Car)
	{
		const float Before = Idm(CB.Car, CB.SpeedCmps, CB.GapCm, V);
		const float GapToCF = CF.Car ? CB.GapCm + VehicleLengthCm + TrailerRearExtraCm + CF.GapCm : BIG_NUMBER;
		const float After = Idm(CB.Car, CB.SpeedCmps, GapToCF, CurLeaderV);
		DeltaOld = After - Before;
	}

	// Seguridad: huecos del mismo criterio que CommitLaneChange (~1,3 s delante y ~1,5 s detras a 110 km/h, mas si se
	// acercan); el IDM del que queda detras solo como limite de frenada (con la T de carretera de los BP, 2,1 s,
	// rechazaba casi cualquier hueco real).
	const float GapFactor = FMath::Clamp(GetDriverGapFactor(), 1.0f, 1.3f);
	bool bSafe = AccNewFollowerAfter >= -100.f * MobilSafeDecel_ms2 || (TB.Car && TB.SpeedCmps <= V);
	if (TF.Car && TF.GapCm < HighwayFrontGapNeededCm(V, TF.SpeedCmps) * GapFactor)
	{
		bSafe = false;
	}
	if (TB.Car)
	{
		const float Closing = TB.SpeedCmps - V;
		if (TB.GapCm < HighwayBackGapNeededCm(V, TB.SpeedCmps) * GapFactor ||
			(Closing > 100.f && TB.GapCm / Closing < 3.f * GapFactor))
		{
			bSafe = false;
		}
	}
	else if (STgt < 6000.f)
	{
		// Recien empezado el tramo del carril destino: el de detras puede estar aun en el tramo anterior.
		bSafe = false;
	}

	// Caracter: los decididos son menos corteses y piden menos ventaja.
	const float D01 = Decisive01(GetDriverDecisiveness());
	const float Politeness = FMath::Clamp(MobilPoliteness * FMath::Lerp(1.5f, 0.5f, D01), 0.f, 1.f);
	const float Threshold = 100.f * MobilThreshold_ms2 * FMath::Lerp(1.3f, 0.7f, D01);
	const float Bias = 100.f * MobilKeepRightBias_ms2 * (IsHeavyVehicle() ? 2.f : 1.f);

	// Ventaja propia (con el sesgo a la derecha); la cortesia con el nuevo seguidor solo cuenta si el hueco ya es
	// seguro: si no, el conductor pone el intermitente y espera a que el de detras le deje sitio (o pase).
	float Incentive = (AccNew - AccNow) + Politeness * DeltaOld;
	Incentive += bToLeft ? -Bias : Bias;
	if (bSafe)
	{
		Incentive += Politeness * DeltaNew;
	}

	// Facilitar la incorporacion: dejar libre el carril derecho si alguien entra por el de aceleracion.
	if (bToLeft)
	{
		if (const ASplineRoad* Feeder = FindMergeFeederInto(Cur))
		{
			if (HasMergingCarAlongside(Feeder))
			{
				Incentive += 100.f * MergeCourtesy_ms2 * FMath::Lerp(1.3f, 0.7f, D01);
			}
		}
	}
	else if (const ASplineRoad* Feeder = FindMergeFeederInto(Target))
	{
		// No volver a la derecha justo cuando alguien se esta incorporando a ese carril.
		if (HasMergingCarAlongside(Feeder))
		{
			Incentive -= 100.f * MergeCourtesy_ms2;
		}
	}

	OutIncentiveCmps2 = Incentive - Threshold;
	bOutSafe = bSafe;
	// Poner el intermitente con el hueco aun corto es normal (el de detras lo abre o pasa); con alguien casi al lado, no.
	if (bOutCanSignal)
	{
		*bOutCanSignal = bSafe || !TB.Car || TB.GapCm >= 0.5f * HighwayBackGapNeededCm(V, TB.SpeedCmps);
	}
	if (bHighwayLogNextEval)
	{
		auto Nm = [](const AActor* A) { return A ? A->GetName().Replace(TEXT("BP_TrafficCar_"), TEXT("")) : FString(TEXT("-")); };
		UE_LOG(LogTemp, Display, TEXT("HWLC %s %s->%s v%.0f inc %.2f (ahora %.2f nuevo %.2f dNew %.2f dOld %.2f p %.2f) seguro %d | CF %s %.0fm %.0f | TF %s %.0fm %.0f | TB %s %.0fm %.0f"),
			*Nm(this), *Cur->GetName(), *Target->GetName(), CmpsToKmh(V), OutIncentiveCmps2 / 100.f, AccNow / 100.f, AccNew / 100.f,
			DeltaNew / 100.f, DeltaOld / 100.f, Politeness, bSafe ? 1 : 0,
			*Nm(CF.Car), CF.GapCm / 100.f, CmpsToKmh(CF.SpeedCmps), *Nm(TF.Car), TF.GapCm / 100.f, CmpsToKmh(TF.SpeedCmps),
			*Nm(TB.Car), TB.GapCm / 100.f, CmpsToKmh(TB.SpeedCmps));
	}
	return true;
}

float ATrafficCar::HighwayFrontGapNeededCm(float VCmps, float FrontVCmps) const
{
	// Mismo criterio que CommitLaneChange (cambio normal).
	const float Closing = FMath::Max(0.f, VCmps - FrontVCmps);
	return FMath::Max(1300.f, VehicleLengthCm * 2.2f + VCmps + Closing * 1.5f + FMath::Clamp(Closing / 350.f, 0.f, 2.5f) * 700.f);
}

float ATrafficCar::HighwayBackGapNeededCm(float VCmps, float BackVCmps) const
{
	const float Closing = FMath::Max(0.f, BackVCmps - VCmps);
	return FMath::Max(1700.f, VehicleLengthCm * 2.8f + BackVCmps * 1.1f + Closing * 2.f + FMath::Clamp(Closing / 350.f, 0.f, 2.5f) * 850.f);
}

bool ATrafficCar::ShouldDelayHighwayMerge(const ASplineRoad* Target, float DistToEndCm) const
{
	if (!Target || !Target->Spline || !Target->VehicleList)
	{
		return false;
	}
	const float STgt = GetCachedDistanceAlongSpline(Target->Spline);
	const float LimitKmh = LaneLimitAt(Target, STgt, SpeedLimitKmh);
	if (LimitKmh < HighwayRulesMinLimitKmh)
	{
		return false; // incorporaciones urbanas: como siempre
	}
	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	// Reserva para la maniobra y para esperar hueco al final: ahi decide la logica de siempre.
	if (DistToEndCm < FMath::Max(8000.f, V * 4.5f))
	{
		return false;
	}
	// Referencia: el coche al que me voy a poner delante (el que viene por detras en el carril destino). El de
	// delante suele ser el anterior que se incorporo, aun lento: tomarlo como referencia encadenaba incorporaciones
	// a ~55 km/h que frenaban el carril derecho. Sin nadie cerca detras, la velocidad de crucero propia.
	FHwNeighbor F, B;
	FindNeighbors(Target, this, STgt, 0.5f * VehicleLengthCm, F, B);
	const float VCruise = KmhToCmps(FMath::Min(LimitKmh * GetDriverSpeedVsLimit(), MaxSpeedKmh));
	const float VWant = (B.Car && B.GapCm < 15000.f)
		? FMath::Min(0.85f * B.SpeedCmps, 0.8f * VCruise)
		: 0.8f * VCruise;
	return V < VWant;
}

float ATrafficCar::ComputeHighwayTargetS(const ASplineRoad* Target) const
{
	// Igual que IsSafeAndUseful: punto del carril destino un poco por delante.
	const float V = FMath::Max(1.f, GetForwardSpeedCmps());
	const float LookAhead = FMath::Clamp(V * (Normal_T_Merge + 0.25f) + 500.f, 350.f, 1400.f);
	const FVector P = GetActorLocation() + GetActorForwardVector() * LookAhead;
	const float Key = Target->Spline->FindInputKeyClosestToWorldLocation(P);
	return Target->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
}

void ATrafficCar::UpdateHighwayLaneChange(float DeltaTime)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, UpdateHighwayLaneChange);
	UWorld* World = GetWorld();
	if (!World || !SplineActor)
	{
		HighwayIntentLane = nullptr;
		return;
	}
	const float Now = World->GetTimeSeconds();

	if (LaneChangeState != ELaneChangeState::None)
	{
		HighwayIntentLane = nullptr;
		return;
	}

	// ---- Intermitente puesto: esperar la antelacion y el hueco, o desistir ----
	if (HighwayIntentLane)
	{
		const bool bAdjacent = HighwayIntentLane == SplineActor->LeftParallel || HighwayIntentLane == SplineActor->RightParallel;
		float Incentive = 0.f;
		bool bSafe = false;
		const bool bEvaluated = bAdjacent && IsHighwayLaneAllowed(HighwayIntentLane) &&
			EvaluateHighwayLaneChange(HighwayIntentLane, Incentive, bSafe);
		const float Elapsed = Now - HighwayIntentStartSec;

		bool bCancel = !bAdjacent;
		// Ya no compensa (con histeresis; si hay alguien en paralelo se sigue esperando).
		if (bEvaluated && Incentive < -100.f * MobilThreshold_ms2 && Elapsed > 1.f)
		{
			bCancel = true;
		}
		if (Elapsed > HighwayIntentLeadSec + HighwaySignalMaxWaitSec)
		{
			bCancel = true;
		}
		if (bCancel)
		{
			HighwayIntentLane = nullptr;
			HighwayLastCancelSec = Now;
			return;
		}

		if (Elapsed >= HighwayIntentLeadSec && bEvaluated && bSafe && Now - HighwayLastCommitTrySec > 0.25f)
		{
			HighwayLastCommitTrySec = Now;
			ASplineRoad* Lane = HighwayIntentLane;
			if (CommitLaneChange(Lane, ComputeHighwayTargetS(Lane)))
			{
				HighwayIntentLane = nullptr;
			}
		}
		return;
	}

	// ---- Decision ----
	HighwayEvalTimer -= DeltaTime;
	if (HighwayEvalTimer > 0.f)
	{
		return;
	}
	HighwayEvalTimer = FMath::FRandRange(0.4f, 0.8f);

	// Plan de glorieta (accesos de 70 km/h): pasarse al carril previsto con hueco; si ya se va bien, nada mas.
	{
		ASplineRoad* RbLane = nullptr;
		bool bRbHold = false;
		if (GetRoundaboutPlanLaneChange(RbLane, bRbHold) && RbLane)
		{
			float Incentive = 0.f;
			bool bSafe = false;
			if (Now - SpawnTime >= SpawnGraceTime && Now - LastLaneChangeWorldTime >= HighwayMinTimeBetweenChangesSec &&
				EvaluateHighwayLaneChange(RbLane, Incentive, bSafe) && bSafe && Now - HighwayLastCommitTrySec > 0.25f)
			{
				HighwayLastCommitTrySec = Now;
				CommitLaneChange(RbLane, ComputeHighwayTargetS(RbLane));
			}
			return;
		}
		if (bRbHold)
		{
			return;
		}
	}

	if (Now - SpawnTime < SpawnGraceTime ||
		Now - LastLaneChangeWorldTime < HighwayMinTimeBetweenChangesSec ||
		Now - HighwayLastCancelSec < 3.f)
	{
		return;
	}

	ASplineRoad* Best = nullptr;
	float BestIncentive = 0.f;
	for (ASplineRoad* Cand : { SplineActor->LeftParallel, SplineActor->RightParallel })
	{
		if (!Cand || !IsLaneChangeCandidateAllowed(Cand) || !IsHighwayLaneAllowed(Cand))
		{
			continue;
		}
		float Incentive = 0.f;
		bool bSafe = false;
		bool bCanSignal = false;
		static const bool bCmdLineLogAll = FParse::Param(FCommandLine::Get(), TEXT("TrafficHighwayLogAll"));
		bHighwayLogNextEval = bCmdLineLogAll;
		const bool bEval = EvaluateHighwayLaneChange(Cand, Incentive, bSafe, &bCanSignal);
		bHighwayLogNextEval = false;
		if (bCmdLineLogAll && !bEval)
		{
			UE_LOG(LogTemp, Display, TEXT("HWLC %s ->%s no evaluable (alguien en paralelo)"), *GetName(), *Cand->GetName());
		}
		if (bEval && bCanSignal && Incentive > BestIncentive)
		{
			Best = Cand;
			BestIncentive = Incentive;
		}
	}

	if (Best)
	{
		static const bool bCmdLineLog = FParse::Param(FCommandLine::Get(), TEXT("TrafficHighwayLog"));
		if (bCmdLineLog || CVarHighwayLog.GetValueOnGameThread() > 0)
		{
			float I = 0.f; bool bS = false;
			bHighwayLogNextEval = true;
			EvaluateHighwayLaneChange(Best, I, bS);
			bHighwayLogNextEval = false;
		}
		const float D01 = Decisive01(GetDriverDecisiveness());
		HighwayIntentLane = Best;
		HighwayIntentStartSec = Now;
		HighwayIntentLeadSec = FMath::Lerp(HighwaySignalLeadSec.Y, HighwaySignalLeadSec.X, D01) * FMath::FRandRange(0.85f, 1.15f);
	}
}

float ATrafficCar::ComputeHighwayNeighborCapCmps() const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ComputeHighwayNeighborCapCmps);
	if (LaneChangeState == ELaneChangeState::Changing || !IsOnHighwayRules())
	{
		return BIG_NUMBER;
	}

	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	const float Half = 0.5f * VehicleLengthCm;
	const float D01 = Decisive01(GetDriverDecisiveness());
	const bool bCourteous = MobilPoliteness * FMath::Lerp(1.5f, 0.5f, D01) >= 0.2f;
	float Cap = BIG_NUMBER;

	auto FrontOn = [&](const ASplineRoad* Side, FHwNeighbor& F) -> const ATrafficCar*
	{
		FHwNeighbor B;
		FindNeighbors(Side, this, GetCachedDistanceAlongSpline(Side->Spline), Half, F, B);
		return Cast<ATrafficCar>(F.Car);
	};
	auto Usable = [](const ASplineRoad* L) { return L && L->Spline && L->VehicleList; };

	// Dejar entrar a quien senaliza hacia mi carril por delante y a velocidad parecida: abrir el hueco que necesita.
	// Los conductores mas decididos no ceden (MOBIL: cortesia baja).
	auto Courtesy = [&](const FHwNeighbor& F)
	{
		const float VF = F.SpeedCmps;
		if (V - VF < 300.f)
		{
			const float Keep = 1.35f * HighwayBackGapNeededCm(VF, V) + 300.f;
			Cap = FMath::Min(Cap, FMath::Max(VF + (F.GapCm - Keep) / 4.f, VF - 400.f));
		}
	};

	for (const ASplineRoad* Side : { SplineActor->LeftParallel, SplineActor->RightParallel })
	{
		if (!Usable(Side) || Side->bIsForcedMergeLane)
		{
			continue;
		}
		FHwNeighbor F;
		const ATrafficCar* C = FrontOn(Side, F);
		if (bCourteous && C && C->HighwayIntentLane == SplineActor &&
			!(C->LaneChangeState == ELaneChangeState::Changing && C->PendingTargetLane == SplineActor))
		{
			Courtesy(F);
		}
	}

	// Tambien a quien se incorpora por el carril de aceleracion a mi carril (art. 72), si va a velocidad parecida.
	if (bCourteous)
	{
		if (const ASplineRoad* Feeder = FindMergeFeederInto(SplineActor))
		{
			if (Usable(Feeder))
			{
				FHwNeighbor F;
				const ATrafficCar* C = FrontOn(Feeder, F);
				if (C && C->SplineActor == Feeder && C->LaneChangeState == ELaneChangeState::WaitingMerge)
				{
					Courtesy(F);
				}
			}
		}
	}

	// No adelantar por la derecha a los coches de los carriles de la izquierda (art. 82 RGC). Por debajo de ~60 km/h
	// es circulacion en paralelo por densidad y se permite ir mas rapido por la derecha.
	const ASplineRoad* Left = SplineActor->LeftParallel;
	for (int32 N = 0; N < 4 && Usable(Left) && !Left->bIsForcedMergeLane; ++N, Left = Left->LeftParallel)
	{
		FHwNeighbor F;
		const ATrafficCar* C = FrontOn(Left, F);
		if (!F.Car || F.SpeedCmps < KmhToCmps(NoRightOvertakeMinKmh))
		{
			continue;
		}
		// Si ese coche ya se esta pasando a mi carril, lo trata el seguimiento normal.
		if (C && C->LaneChangeState == ELaneChangeState::Changing && C->PendingTargetLane == SplineActor)
		{
			continue;
		}
		// Quedarse detras a distancia de seguimiento normal (~60 % del hueco de cambio de carril, ~28 m a 110 km/h),
		// no pegado en su angulo muerto: asi puede senalizar para volver a la derecha y se le deja sitio.
		const float Keep = FMath::Max(500.f, 0.6f * HighwayBackGapNeededCm(F.SpeedCmps, V));
		Cap = FMath::Min(Cap, FMath::Max(F.SpeedCmps + (F.GapCm - Keep) / 5.f, F.SpeedCmps - 300.f));
	}
	return Cap;
}

float ATrafficCar::ComputeHighwayMergeCapCmps() const
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ComputeHighwayMergeCapCmps);
	// Esperando hueco en el carril de aceleracion de una autovia: en lugar de frenar hasta parar donde este (logica
	// urbana de ceda), ajustar la velocidad para meterse detras del coche que va a la par en el carril destino. Si se
	// acaba el carril sin hueco, el termino de fin de carril lo detiene al final.
	const ASplineRoad* Lane = SplineActor;
	if (!Lane || !Lane->bIsForcedMergeLane || LaneChangeState != ELaneChangeState::WaitingMerge)
	{
		return BIG_NUMBER;
	}
	const ASplineRoad* Target = Lane->MergeTargetLane;
	if (!Target || !Target->Spline || !Target->VehicleList)
	{
		return BIG_NUMBER;
	}
	const float STgt = GetCachedDistanceAlongSpline(Target->Spline);
	if (LaneLimitAt(Target, STgt, SpeedLimitKmh) < HighwayRulesMinLimitKmh)
	{
		return BIG_NUMBER;
	}
	const float V = FMath::Max(0.f, GetForwardSpeedCmps());
	FHwNeighbor F, B;
	FindNeighbors(Target, this, STgt, 0.5f * VehicleLengthCm, F, B);
	if (!F.Car || F.GapCm >= HighwayFrontGapNeededCm(V, F.SpeedCmps))
	{
		return BIG_NUMBER;
	}
	// Ir algo mas despacio que el de al lado hasta quedar detras de el con hueco.
	return FMath::Max(F.SpeedCmps - 200.f, 0.8f * F.SpeedCmps);
}

bool ATrafficCar::IsHighwayMergeLane() const
{
	const ASplineRoad* Lane = SplineActor;
	if (!Lane || !Lane->bIsForcedMergeLane || !Lane->MergeTargetLane || !Lane->MergeTargetLane->Spline)
	{
		return false;
	}
	const ASplineRoad* T = Lane->MergeTargetLane;
	return LaneLimitAt(T, GetCachedDistanceAlongSpline(T->Spline), SpeedLimitKmh) >= HighwayRulesMinLimitKmh;
}
