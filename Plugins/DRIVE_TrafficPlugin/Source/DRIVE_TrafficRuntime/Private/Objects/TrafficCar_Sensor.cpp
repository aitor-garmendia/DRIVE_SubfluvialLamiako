// ATrafficCar -- Sensor frontal: frena por cualquier coche que invada la trayectoria inmediata.
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)
//
// La IA por carriles solo conoce a su lider dentro del VehicleList del carril. En las zonas de conflicto
// (incorporacion a la glorieta, caja de un cruce, carriles que confluyen) un coche de otro carril puede
// cruzarse delante sin ser "lider" de nadie hasta que ya ha chocado. Este sensor mira posiciones reales:
// recorre la trayectoria de los proximos metros y busca coches cuya huella (tres circulos a lo largo del
// coche) la toque. Si dos coches se frenan mutuamente, pasa el de mayor prioridad (anillo > via normal >
// acceso con ceda) y, a igualdad, el que esta mas cerca del punto de conflicto.

#include "Objects/TrafficCar.h"
#include "Components/TrafficTrailerComponent.h"
#include "ProfilingDebugging/CsvProfiler.h"
CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Components/VehicleListComponent.h"
#include "Components/TrafficRoundaboutController.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"

namespace
{
	float SensorHalfWidthCm(const ATrafficCar* Car)
	{
		return Car && Car->IsHeavyVehicle() ? 105.f : 92.f;
	}

	// Prioridad de paso en un conflicto mutuo: 3 anillo de glorieta, 2 via normal / dentro del cruce,
	// 1 acceso con ceda/stop o acceso a glorieta.
	int32 SensorRank(const ATrafficCar* Car)
	{
		const ASplineRoad* L = Car ? Car->SplineActor : nullptr;
		if (!L) return 1;
		if (L->bIsRoundaboutRing) return 3;
		if (L->bIsRoundaboutApproach) return 1;
		if (L->ApproachRule == ETrafficApproachRule::Yield || L->ApproachRule == ETrafficApproachRule::Stop) return 1;
		return 2;
	}
}

float ATrafficCar::GetForwardSensorCapCmps(float CurrentSpeedCmps)
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	// Lejos de la camara tambien mira (antes no, y los coches se atravesaban), pero solo unas veces por segundo.
	if (bKinematicLOD && Now - LastSensorSec < 0.15 && Now >= LastSensorSec)
	{
		return LastSensorCapCmps;
	}
	LastSensorSec = Now + (bKinematicLOD ? FMath::FRandRange(0.f, 0.03f) : 0.f);
	LastSensorCapCmps = ComputeForwardSensorCapCmps(CurrentSpeedCmps);
	return LastSensorCapCmps;
}

float ATrafficCar::ComputeForwardSensorCapCmps(float CurrentSpeedCmps)
{
	CSV_SCOPED_TIMING_STAT(TrafficAI, ComputeForwardSensorCapCmps);
	SensorBlocker = nullptr;
	SensorGapCm = BIG_NUMBER;

	if (!bUseForwardSensor || !SplineActor || !SplineActor->Spline || !GetWorld())
	{
		return BIG_NUMBER;
	}
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry)
	{
		return BIG_NUMBER;
	}

	const float V = FMath::Max(0.f, CurrentSpeedCmps);
	const float LookAhead = FMath::Clamp(
		FMath::Max(SensorMinLookAheadCm, V * SensorLookAheadSec + V * V / (2.f * SensorComfortDecelCmps2)),
		SensorMinLookAheadCm, 6000.f);

	// ---- Trayectoria: frente del coche y centro del carril (y del siguiente si este se acaba) ----
	const FVector Loc = GetActorLocation();
	const FVector Fwd = GetActorForwardVector().GetSafeNormal2D();
	const float HalfLen = VehicleLengthCm * 0.5f;
	const FVector Front = Loc + Fwd * HalfLen;

	TArray<FVector, TInlineAllocator<48>> Path;
	TArray<float, TInlineAllocator<48>> PathDist;
	Path.Add(Front);
	PathDist.Add(0.f);

	const ASplineRoad* Road = SplineActor;
	const USplineComponent* Sp = Road->Spline;
	float Len = Sp->GetSplineLength();
	bool bLoop = Road->VehicleList && Road->VehicleList->bLoopLane;
	float S = GetCachedDistanceAlongSpline(SplineActor->Spline) + HalfLen;
	bool bSwitchedRoad = false;
	const float Step = 150.f;
	float Acc = 0.f;
	FVector Prev = Front;

	// En el anillo la trayectoria no da vueltas: al llegar a la salida elegida sigue por ella (si no, el coche
	// que va a salir se frenaba por el que circula mas alla de su salida).
	float RingToExitCm = -1.f;
	float RingTravelCm = 0.f;
	if (bLoop && Road->bIsRoundaboutRing && DesiredRoundaboutExitRoad && DesiredRoundaboutExitRoad->Spline &&
		ActiveRoundaboutController && Len > KINDA_SMALL_NUMBER)
	{
		const float ExitS = ActiveRoundaboutController->GetExitSForExitLane(DesiredRoundaboutExitRoad);
		if (ExitS >= 0.f)
		{
			float FromCenter = FMath::Fmod(ExitS - (S - HalfLen), Len);
			if (FromCenter < 0.f)
			{
				FromCenter += Len;
			}
			// Con el morro ya pasado el punto de salida, se sigue directamente por la salida.
			RingToExitCm = FMath::Max(0.f, FromCenter - HalfLen);
		}
	}

	// Giro por el cruce en curso: la trayectoria es el recorrido interior (acceso -> salida) y luego el carril de
	// salida; no el carril de salida desde la proyeccion del coche (miraba en diagonal y frenaba por coches de otro
	// carril, p. ej. el que espera en el ceda de la via a la que gira).
	if (IsIntersectionTurnActive())
	{
		TArray<FVector> TurnPts;
		BuildPlannedIntersectionPathSamples(TurnPts);
		int32 Closest = 0;
		float BestD2 = BIG_NUMBER;
		for (int32 i = 0; i < TurnPts.Num(); ++i)
		{
			const float D2 = FVector::DistSquared2D(Front, TurnPts[i]);
			if (D2 < BestD2)
			{
				BestD2 = D2;
				Closest = i;
			}
		}
		for (int32 i = Closest + 1; i < TurnPts.Num() && Acc < LookAhead && Path.Num() < 48; ++i)
		{
			FVector P = TurnPts[i];
			P.Z = Front.Z;
			Acc += FVector::Dist2D(Prev, P);
			Path.Add(P);
			PathDist.Add(Acc);
			Prev = P;
		}
		S = FMath::Clamp(IntersectionExitSampleForwardCm, 150.f, Len);
	}

	while (Acc < LookAhead && Path.Num() < 48)
	{
		S += Step;
		FVector P;
		if (RingToExitCm >= 0.f && !bSwitchedRoad)
		{
			RingTravelCm += Step;
			if (RingTravelCm >= RingToExitCm)
			{
				bSwitchedRoad = true;
				Road = DesiredRoundaboutExitRoad;
				Sp = Road->Spline;
				Len = Sp->GetSplineLength();
				bLoop = Road->VehicleList && Road->VehicleList->bLoopLane;
				S = 0.f;
				RingToExitCm = -1.f;
			}
		}
		if (S <= Len || bLoop)
		{
			P = Sp->GetLocationAtDistanceAlongSpline(bLoop ? FMath::Fmod(S, FMath::Max(Len, 1.f)) : S, ESplineCoordinateSpace::World);
		}
		else
		{
			// Fin del carril: continuar por el siguiente conocido (salida del cruce, anillo, siguiente tramo).
			const ASplineRoad* Next = nullptr;
			float NextS = 0.f;
			if (!bSwitchedRoad)
			{
				if (Road->bIsIntersectionApproach && DesiredExitRoad)
				{
					Next = DesiredExitRoad;
				}
				else if (Road->bIsRoundaboutApproach && ActiveRoundaboutController && ActiveRoundaboutController->RingLane)
				{
					Next = ActiveRoundaboutController->RingLane;
					NextS = FMath::Max(0.f, ActiveRoundaboutController->GetEntrySForApproach(Road));
				}
				else if (PendingNextRoad)
				{
					Next = PendingNextRoad;
				}
				else if (PlannedNextRoad)
				{
					Next = PlannedNextRoad;
				}
				else if (Road->NextRoads.Num() > 0)
				{
					Next = Road->NextRoads[0];
				}
			}
			if (Next && Next->Spline)
			{
				bSwitchedRoad = true;
				Road = Next;
				Sp = Next->Spline;
				Len = Sp->GetSplineLength();
				bLoop = Next->VehicleList && Next->VehicleList->bLoopLane;
				S = NextS;
				P = Sp->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
			}
			else
			{
				// Sin continuacion conocida: seguir recto en la direccion del final del carril.
				const FVector Dir = (Prev - Path[FMath::Max(0, Path.Num() - 2)]).GetSafeNormal2D();
				P = Prev + (Dir.IsNearlyZero() ? Fwd : Dir) * Step;
			}
		}
		P.Z = Front.Z;
		Acc += FVector::Dist2D(Prev, P);
		Path.Add(P);
		PathDist.Add(Acc);
		Prev = P;
	}

	// ---- Coches cercanos que tocan la trayectoria ----
	TArray<ATrafficCar*> Nearby;
	// (con remolques, el centro del camion puede estar a 14 m de la parte trasera del conjunto)
	const float QueryMarginCm = UTrafficTrailerComponent::GetNumTrailers() > 0 ? 1800.f : 800.f;
	Registry->QueryCarsInRadius(Front + Fwd * (0.5f * LookAhead), 0.5f * LookAhead + QueryMarginCm, Nearby);

	const float MyHalfW = SensorHalfWidthCm(this);
	float BestGap = BIG_NUMBER;
	float BestOtherAlongCmps = 0.f;
	ATrafficCar* Best = nullptr;

	for (ATrafficCar* Other : Nearby)
	{
		if (!Other || Other == this || !Other->IsPoolActive())
		{
			continue;
		}
		const FVector OLoc = Other->GetActorLocation();
		// Otro nivel (paso inferior/superior): la busqueda y el contacto son en planta, y los coches del Eje32 frenaban
		// por los del anillo de Artaza, 10 m por encima. Margen para rampas: 3 m + 10 % de la distancia en planta.
		if (FMath::Abs(OLoc.Z - Loc.Z) > 300.f + 0.1f * FVector::Dist2D(OLoc, Loc))
		{
			continue;
		}
		const FVector OFwd = Other->GetActorForwardVector().GetSafeNormal2D();
		const float OHalfW = SensorHalfWidthCm(Other);
		const float OHalfL = Other->VehicleLengthCm * 0.5f;
		const float Off = FMath::Max(0.f, OHalfL - OHalfW);
		TArray<FVector, TInlineAllocator<12>> Circles;
		Circles.Add(OLoc);
		Circles.Add(OLoc + OFwd * Off);
		Circles.Add(OLoc - OFwd * Off);
		// Remolque: circulos cada ~2,5 m a lo largo de donde esta de verdad (en una curva no va detras en linea recta).
		if (const UTrafficTrailerComponent* Trailer = Other->TrailerComponent.Get())
		{
			FVector TC, TF;
			float TH = 0.f;
			if (Trailer->GetTrailerFootprint(TC, TF, TH))
			{
				const float Reach = FMath::Max(0.f, TH - OHalfW);
				const int32 Num = 6;
				for (int32 k = 0; k < Num; ++k)
				{
					Circles.Add(TC + TF * FMath::Lerp(-Reach, Reach, k / float(Num - 1)));
				}
			}
		}
		const float Contact = MyHalfW + OHalfW + SensorLateralMarginCm;
		const float Contact2 = Contact * Contact;

		// Solo cuenta lo que queda por delante en el sentido de la trayectoria: un coche al lado o detras del
		// morro (p.ej. el del anillo junto al que se incorpora) no impide avanzar; al avanzar nos alejamos de el.
		float HitDist = -1.f;
		for (int32 i = 0; i < Path.Num() && HitDist < 0.f; ++i)
		{
			const FVector Dir = (i + 1 < Path.Num() ? Path[i + 1] - Path[i] : Path[i] - Path[FMath::Max(0, i - 1)]).GetSafeNormal2D();
			for (const FVector& C : Circles)
			{
				if (FVector::DistSquared2D(Path[i], C) < Contact2 && FVector::DotProduct(C - Path[i], Dir.IsNearlyZero() ? Fwd : Dir) > 0.f)
				{
					HitDist = PathDist[i];
					break;
				}
			}
		}
		if (HitDist < 0.f || HitDist >= BestGap)
		{
			continue;
		}

		// Conflicto mutuo: si el otro tambien frena por mi, pasa el de mayor prioridad (a igualdad, el mas
		// cercano al conflicto). A muy corta distancia se frena siempre (nunca empujar a otro coche).
		// Bloqueo mutuo a muy corta distancia (p.ej. casi de lado tras una incorporacion): pasa el que va delante en
		// el carril (si soy el lider del otro, al avanzar me alejo de el). Antes frenaban los dos para siempre.
		if (Other->SensorBlocker == this && Other->VehicleLeader == this)
		{
			continue;
		}
		// Bloqueo mutuo a corta distancia con los dos casi parados (p.ej. el que entra con el morro dentro del anillo
		// y el del anillo que llega por detras): pasa el que esta fisicamente mas adelantado respecto al otro (al
		// avanzar se aleja de el). Antes frenaban los dos para siempre y la glorieta se bloqueaba.
		if (Other->SensorBlocker == this && HitDist <= SensorStandstillGapCm + 150.f &&
			V < 100.f && Other->GetVelocity().Size2D() < 100.f)
		{
			const float IAmAheadOfOther = FVector::DotProduct(Loc - OLoc, OFwd);
			const float OtherAheadOfMe = FVector::DotProduct(OLoc - Loc, Fwd);
			if (IAmAheadOfOther > OtherAheadOfMe + 50.f ||
				(FMath::Abs(IAmAheadOfOther - OtherAheadOfMe) <= 50.f && GetUniqueID() < Other->GetUniqueID()))
			{
				continue;
			}
		}
		if (Other->SensorBlocker == this && HitDist > SensorStandstillGapCm + 150.f)
		{
			const int32 MyRank = SensorRank(this);
			const int32 OtherRank = SensorRank(Other);
			const float OtherGap = Other->SensorGapCm;
			const bool bIGo =
				MyRank > OtherRank ||
				(MyRank == OtherRank && (HitDist + 50.f < OtherGap || (FMath::Abs(HitDist - OtherGap) <= 50.f && GetUniqueID() < Other->GetUniqueID())));
			if (bIGo)
			{
				continue;
			}
		}

		BestGap = HitDist;
		Best = Other;
		const FVector OVel = Other->GetVelocity();
		BestOtherAlongCmps = FMath::Max(0.f, FVector::DotProduct(OVel, Fwd));
	}

	if (!Best)
	{
		return BIG_NUMBER;
	}

	SensorBlocker = Best;
	SensorGapCm = BestGap;

	// Velocidad para poder parar a SensorStandstillGapCm del obstaculo (sumando lo que este avance en mi sentido).
	const float Free = FMath::Max(0.f, BestGap - SensorStandstillGapCm);
	return FMath::Sqrt(BestOtherAlongCmps * BestOtherAlongCmps + 2.f * SensorComfortDecelCmps2 * Free);
}
