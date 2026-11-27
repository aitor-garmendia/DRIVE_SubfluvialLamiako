// ATrafficCar -- Metricas de trafico y de seguridad.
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

void ATrafficCar::UpdateTrafficMetrics(float DeltaTime)
{
	if (!bPoolActive || DeltaTime <= 0.f)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UGameInstance* GI = World->GetGameInstance();
	if (!GI)
	{
		return;
	}

	UTrafficMetricsSubsystem* Metrics =
		GI->GetSubsystem<UTrafficMetricsSubsystem>();

	if (!Metrics)
	{
		return;
	}

	const float CurrentSpeedKmh = GetForwardSpeedKmh();

	Metrics->NotifyVehicleSpeedSample(this, CurrentSpeedKmh, DeltaTime);

	if (bMetricsHasLastLocation)
	{
		const float DistanceDeltaCm =
			FVector::Dist(GetActorLocation(), MetricsLastLocation);

		Metrics->NotifyVehicleDistanceSample(this, DistanceDeltaCm);
	}

	MetricsLastLocation = GetActorLocation();
	bMetricsHasLastLocation = true;

	const bool bStopped = CurrentSpeedKmh < 1.0f;

	if (bStopped)
	{
		Metrics->NotifyVehicleStoppedSample(this, DeltaTime);
	}
	else
	{
		Metrics->NotifyVehicleMovingSample(this);
	}

	const float SpeedDropKmh = MetricsLastSpeedKmh - CurrentSpeedKmh;

	if (SpeedDropKmh > 8.0f)
	{
		Metrics->NotifyVehicleHardBrake(this);
	}

	if (SplineActor && SplineActor->Spline && VehicleLeader)
	{
		float GapCm = BIG_NUMBER;
		float DvCmps = 0.f;
		float VMeCmps = 0.f;
		float VLeadCmps = 0.f;

		if (GetLeaderGapAndDv(SplineActor->Spline, VehicleLeader, GapCm, DvCmps, VMeCmps, VLeadCmps))
		{
			Metrics->NotifyVehicleBehindLeaderSample(this, GapCm, DeltaTime);
		}
	}

	MetricsLastSpeedKmh = CurrentSpeedKmh;
}

void ATrafficCar::UpdateTrafficSafetyMetrics(float DeltaTime)
{
	if (!bPoolActive || DeltaTime <= 0.f)
	{
		return;
	}

	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	UGameInstance* GI = World->GetGameInstance();
	if (!GI)
	{
		return;
	}

	UTrafficMetricsSubsystem* Metrics =
		GI->GetSubsystem<UTrafficMetricsSubsystem>();

	if (!Metrics)
	{
		return;
	}

	const float Now = Metrics->GetSimTimeSeconds();

	// ==========================================================
	// 1. DISTANCIA MÍNIMA Y TTC BAJO CON EL VEHÍCULO LÍDER
	// ==========================================================

	if (SplineActor && SplineActor->Spline && VehicleLeader)
	{
		float GapCm = BIG_NUMBER;
		float DvCmps = 0.f;
		float VMeCmps = 0.f;
		float VLeadCmps = 0.f;

		if (GetLeaderGapAndDv(
			SplineActor->Spline,
			VehicleLeader,
			GapCm,
			DvCmps,
			VMeCmps,
			VLeadCmps))
		{
			// Distancia mínima global.
			if (GapCm < 250.f &&
				(Now - LastMinDistanceEventTime) >= SafetyEventCooldownSec)
			{
				Metrics->NotifySafetyEvent(
					this,
					ETrafficSafetyEventType::MinDistance,
					GapCm,
					TEXT("Distancia muy baja con el vehiculo lider"),
					Cast<ATrafficCar>(VehicleLeader),
					SplineActor
				);

				LastMinDistanceEventTime = Now;
			}

			// TTC = Time To Collision.
			// Solo tiene sentido si me acerco al líder.
			if (DvCmps > 0.f)
			{
				const float TTC =
					GapCm / FMath::Max(1.f, DvCmps);

				if (TTC < 1.2f &&
					(Now - LastLowTTCEventTime) >= SafetyEventCooldownSec)
				{
					Metrics->NotifySafetyEvent(
						this,
						ETrafficSafetyEventType::LowTTC,
						TTC,
						TEXT("TTC bajo con el vehiculo lider"),
						Cast<ATrafficCar>(VehicleLeader),
						SplineActor
					);

					LastLowTTCEventTime = Now;
				}
			}
		}
	}

	// ==========================================================
	// 2. EXCESO DE VELOCIDAD RESPECTO AL CARRIL
	// ==========================================================

	if (SplineActor)
	{
		const float LaneLimitKmh =
			SplineActor->bOverrideSpeedLimit
			? GetCurrentLaneSpeedLimitKmh()
			: SpeedLimitKmh;

		const float CurrentSpeedKmh =
			GetForwardSpeedKmh();

		const float OverspeedKmh =
			CurrentSpeedKmh - LaneLimitKmh;

		if (OverspeedKmh > 7.f &&
			(Now - LastOverspeedEventTime) >= SafetyEventCooldownSec)
		{
			Metrics->NotifySafetyEvent(
				this,
				ETrafficSafetyEventType::Overspeed,
				OverspeedKmh,
				TEXT("Velocidad superior al limite del carril"),
				nullptr,
				SplineActor
			);

			LastOverspeedEventTime = Now;
		}
	}

	// ==========================================================
	// 3. SOLAPE / COLISIÓN APROXIMADA CON LÍDER
	// ==========================================================

	if (SplineActor && SplineActor->Spline && VehicleLeader)
	{
		float GapCm = BIG_NUMBER;
		float DvCmps = 0.f;
		float VMeCmps = 0.f;
		float VLeadCmps = 0.f;

		if (GetLeaderGapAndDv(
			SplineActor->Spline,
			VehicleLeader,
			GapCm,
			DvCmps,
			VMeCmps,
			VLeadCmps))
		{
			if (GapCm < 30.f &&
				(Now - LastOverlapEventTime) >= SafetyEventCooldownSec)
			{
				Metrics->NotifySafetyEvent(
					this,
					ETrafficSafetyEventType::Overlap,
					GapCm,
					TEXT("Posible solape o colision con lider"),
					Cast<ATrafficCar>(VehicleLeader),
					SplineActor
				);

				LastOverlapEventTime = Now;
			}
		}
	}
}
