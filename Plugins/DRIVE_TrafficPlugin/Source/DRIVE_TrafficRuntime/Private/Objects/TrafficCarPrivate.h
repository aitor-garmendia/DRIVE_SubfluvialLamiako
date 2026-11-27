#pragma once

// Helpers internos compartidos por los ficheros TrafficCar*.cpp.
// (Antes vivian en un namespace anonimo dentro de TrafficCar.cpp.)

#include "CoreMinimal.h"
#include "Components/SplineComponent.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"

class ATrafficCar;

namespace TrafficCarPrivate
{
	inline bool IsFiniteF(float x) { return FMath::IsFinite(x); }

	inline float ProjectedSpeedOnSpline(const USplineComponent* Spline, float S, const FVector& WorldVelocity)
	{
		const FVector T = Spline->GetTangentAtDistanceAlongSpline(S, ESplineCoordinateSpace::World).GetSafeNormal();
		return FVector::DotProduct(WorldVelocity, T);
	}

	inline float LocalCurvatureApprox(const USplineComponent* Spline, float S, float Delta = 50.f)
	{
		const float s0 = FMath::Clamp(S - Delta, 0.f, Spline->GetSplineLength());
		const float s1 = FMath::Clamp(S + Delta, 0.f, Spline->GetSplineLength());
		const FVector t0 = Spline->GetTangentAtDistanceAlongSpline(s0, ESplineCoordinateSpace::World).GetSafeNormal();
		const FVector t1 = Spline->GetTangentAtDistanceAlongSpline(s1, ESplineCoordinateSpace::World).GetSafeNormal();
		float d = FMath::Clamp(FVector::DotProduct(t0, t1), -1.f, 1.f);
		return FMath::Acos(d);
	}

	inline ASplineRoad* FindRightMostLaneFrom(ASplineRoad* StartLane)
	{
		if (!StartLane)
		{
			return nullptr;
		}

		ASplineRoad* Current = StartLane;
		ASplineRoad* LastValid = StartLane;

		TSet<ASplineRoad*> Visited;

		while (Current && !Visited.Contains(Current))
		{
			Visited.Add(Current);
			LastValid = Current;

			if (Current->LaneSide == ETrafficLaneSide::RightMost)
			{
				return Current;
			}

			if (Current->RightParallel)
			{
				Current = Current->RightParallel;
			}
			else
			{
				break;
			}
		}

		return LastValid;
	}

	// ================= Consultas al registro de vehiculos =================
	// Sustituyen a UGameplayStatics::GetAllActorsOfClass(ATrafficCar), que recorria todos los
	// actores del mundo (incluidos los coches dormidos del pool) y reservaba memoria en cada
	// llamada, varias veces por coche y frame. Los bucles que las usan mantienen sus filtros
	// originales, asi que los buckets solo tienen que ser un superconjunto correcto.

	using FTrafficCarList = TArray<ATrafficCar*, TInlineAllocator<64>>;

	inline const TArray<ATrafficCar*>& EmptyCarArray()
	{
		static const TArray<ATrafficCar*> Empty;
		return Empty;
	}

	/** Coches cambiando de carril / en incorporacion / con reservas. */
	inline const TArray<ATrafficCar*>& RegistryLaneActivityCars(const UObject* Context)
	{
		UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(Context);
		return Registry ? Registry->GetLaneActivityCars() : EmptyCarArray();
	}

	/** Coches activos cuyo carril actual es Lane. */
	inline const TArray<ATrafficCar*>& RegistryCarsOnLane(const UObject* Context, const ASplineRoad* Lane)
	{
		UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(Context);
		return Registry ? Registry->GetCarsOnLane(Lane) : EmptyCarArray();
	}

	inline const TArray<ATrafficCar*>& RegistryCarsOnForcedMergeLanes(const UObject* Context)
	{
		UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(Context);
		return Registry ? Registry->GetCarsOnForcedMergeLanes() : EmptyCarArray();
	}

	inline const TArray<ATrafficCar*>& RegistryCarsOnIntersectionApproaches(const UObject* Context)
	{
		UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(Context);
		return Registry ? Registry->GetCarsOnIntersectionApproaches() : EmptyCarArray();
	}

	/** Coches en Lane + coches con actividad de cambio de carril, sin duplicados. */
	inline void GatherCarsAffectingLane(const UObject* Context, const ASplineRoad* Lane, FTrafficCarList& Out)
	{
		Out.Reset();
		if (UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(Context))
		{
			Registry->ForEachCarAffectingLane(Lane, [&Out](ATrafficCar* Car)
			{
				Out.Add(Car);
				return true;
			});
		}
	}
}
