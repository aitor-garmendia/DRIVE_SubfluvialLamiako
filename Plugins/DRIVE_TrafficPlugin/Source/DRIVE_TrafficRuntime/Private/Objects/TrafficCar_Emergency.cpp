// ATrafficCar -- Averias, policia y vehiculos/corredor de emergencia.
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

void ATrafficCar::TriggerBreakdown()
{
	if (!CanBreakDownSafely())
	{
		return;
	}

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(BreakdownResolveTimerHandle);
	}

	EmergencyState = ETrafficEmergencyState::BrokenDown;

	ForceEmergencyStop();
	ApplyBreakdownVisuals();

	RegisterSelfAsObstacle();
	CallPolice();

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().SetTimer(
			BreakdownResolveTimerHandle,
			this,
			&ATrafficCar::ResolveBreakdown,
			BreakdownDurationBeforePoliceSec,
			false
		);
	}
}

void ATrafficCar::TriggerBreakdownCustom(bool bAutoResolve, float AutoResolveDelaySec)
{
	// Primero ejecutamos el comportamiento antiguo que ya sabemos que funciona:
	// rojo, parada, obstáculo y estado de emergencia.
	TriggerBreakdown();

	// Si TriggerBreakdown no ha podido romper el coche, salimos.
	if (EmergencyState == ETrafficEmergencyState::None)
	{
		return;
	}

	if (!GetWorld())
	{
		return;
	}

	// TriggerBreakdown siempre crea un timer por defecto.
	// Lo borramos para que mande la configuración del panel.
	GetWorld()->GetTimerManager().ClearTimer(BreakdownResolveTimerHandle);

	if (bAutoResolve)
	{
		const float SafeDelay = FMath::Max(0.1f, AutoResolveDelaySec);

		GetWorld()->GetTimerManager().SetTimer(
			BreakdownResolveTimerHandle,
			this,
			&ATrafficCar::ResolveBreakdown,
			SafeDelay,
			false
		);
	}
}

bool ATrafficCar::IsInIncident() const
{
	return EmergencyState == ETrafficEmergencyState::BrokenDown
		|| EmergencyState == ETrafficEmergencyState::WaitingPolice
		|| EmergencyState == ETrafficEmergencyState::BeingFixed;
}

float ATrafficCar::GetCurrentSplineDistanceCm() const
{
	if (!SplineActor || !SplineActor->Spline)
	{
		return -1.f;
	}

	return GetCachedDistanceAlongSpline(SplineActor->Spline);
}

void ATrafficCar::CallPolice()
{
	EmergencyState = ETrafficEmergencyState::WaitingPolice;
}

void ATrafficCar::ResolveBreakdown()
{
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(BreakdownResolveTimerHandle);
	}

	UnregisterSelfAsObstacle();

	EmergencyState = ETrafficEmergencyState::None;

	ClearBreakdownVisuals();

	if (MoveComp)
	{
		MoveComp->SetHandbrakeInput(false);
		MoveComp->SetBrakeInput(0.f);
		MoveComp->SetThrottleInput(0.25f);
		MoveComp->SetSteeringInput(0.f);
	}
}

void ATrafficCar::ForceEmergencyStop()
{
	TargetSpeedKmh = 0.f;

	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(1.f);
		MoveComp->SetHandbrakeInput(true);
		MoveComp->SetSteeringInput(0.f);
	}

	if (bKinematicLOD)
	{
		KinematicSpeedCmps = 0.f;
	}

	if (USkeletalMeshComponent* VehicleMesh = GetMesh())
	{
		VehicleMesh->SetPhysicsLinearVelocity(FVector::ZeroVector);
		VehicleMesh->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
	}
}

void ATrafficCar::ApplyBreakdownVisuals()
{
	if (bBreakdownMaterialApplied || !BreakdownMaterial)
	{
		return;
	}

	USkeletalMeshComponent* VehicleMesh = GetMesh();
	if (!VehicleMesh)
	{
		return;
	}

	OriginalVehicleMaterials.Reset();

	const int32 MaterialCount = VehicleMesh->GetNumMaterials();

	for (int32 i = 0; i < MaterialCount; ++i)
	{
		OriginalVehicleMaterials.Add(VehicleMesh->GetMaterial(i));
		VehicleMesh->SetMaterial(i, BreakdownMaterial);
	}

	bBreakdownMaterialApplied = true;
}

void ATrafficCar::ClearBreakdownVisuals()
{
	if (!bBreakdownMaterialApplied)
	{
		return;
	}

	USkeletalMeshComponent* VehicleMesh = GetMesh();
	if (!VehicleMesh)
	{
		return;
	}

	for (int32 i = 0; i < OriginalVehicleMaterials.Num(); ++i)
	{
		VehicleMesh->SetMaterial(i, OriginalVehicleMaterials[i]);
	}

	OriginalVehicleMaterials.Reset();
	bBreakdownMaterialApplied = false;
}

bool ATrafficCar::CanBreakDownSafely() const
{
	if (!bCanBreakDown || EmergencyState != ETrafficEmergencyState::None)
	{
		return false;
	}

	if (!MoveComp || !bPoolActive || !SplineActor || !SplineActor->Spline || !SplineActor->VehicleList)
	{
		return false;
	}

	// No permitir averías durante cambios de carril ni justo después.
	if (LaneChangeState != ELaneChangeState::None)
	{
		return false;
	}

	if (PendingTargetLane != nullptr || PreviousSpline != nullptr || PendingTargetS >= 0.f)
	{
		return false;
	}

	// No permitir averías durante transición entre splines.
	if (bRoadTransitionInProgress || bInRoadTransitionGrace || PendingNextRoad != nullptr)
	{
		return false;
	}

	if (GetWorld())
	{
		const float Now = GetWorld()->GetTimeSeconds();

		// Margen extra tras cualquier cambio de carril.
		// Aunque LaneChangeState ya sea None, físicamente puede seguir algo cruzado.
		if ((Now - LastLaneChangeWorldTime) < 1.5f)
		{
			return false;
		}

		// Margen extra tras cualquier cambio de carretera/spline.
		if ((Now - LastRoadTransitionTime) < 1.0f)
		{
			return false;
		}
	}

	// Comprobar que está realmente centrado en su carril actual.
	const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);
	const float LaneLen = SplineActor->Spline->GetSplineLength();

	const FVector LaneLocation =
		SplineActor->Spline->GetLocationAtDistanceAlongSpline(
			MyS,
			ESplineCoordinateSpace::World
		);

	const FRotator LaneRotation =
		SplineActor->Spline->GetRotationAtDistanceAlongSpline(
			MyS,
			ESplineCoordinateSpace::World
		);

	const FVector LaneRight = UKismetMathLibrary::GetRightVector(LaneRotation);

	const FVector ExpectedCenter = LaneLocation + LaneRight * LaneCenterOffsetCm;

	const float LateralErrorCm =
		FMath::Abs(FVector::DotProduct(GetActorLocation() - ExpectedCenter, LaneRight));

	if (LateralErrorCm > 90.f)
	{
		return false;
	}

	// Evitamos averías en zonas especialmente conflictivas.
	if (SplineActor->bIsIntersectionApproach ||
		SplineActor->bIsIntersectionExit ||
		SplineActor->bIsRoundaboutApproach ||
		SplineActor->bIsRoundaboutRing ||
		SplineActor->bIsRoundaboutExit)
	{
		return false;
	}

	// No romper cerca del spawn/inicio del carril.
	if (MyS < MinBreakdownDistanceFromLaneStartCm)
	{
		return false;
	}

	// No romper cerca del final del carril.
	if ((LaneLen - MyS) < MinBreakdownDistanceFromLaneEndCm)
	{
		return false;
	}

	// Comprobamos si hay un coche detrás demasiado cerca o demasiado rápido.
	AActor* Pred = nullptr;
	AActor* Succ = nullptr;

	SplineActor->VehicleList->GetNeighborsByDistance(MyS, Pred, Succ);

	ATrafficCar* BackCar = Cast<ATrafficCar>(Pred);

	if (BackCar && BackCar != this && BackCar->MoveComp && BackCar->IsPoolActive())
	{
		float BackS = 0.f;

		if (SplineActor->VehicleList->GetDistanceOf(BackCar, BackS))
		{
			const float MyHalf = VehicleLengthCm * 0.5f;
			const float BackHalf = BackCar->VehicleLengthCm * 0.5f;

			const float GapCm = MyS - BackS - MyHalf - BackHalf;

			if (GapCm < 0.f)
			{
				return false;
			}

			const float BackSpeedCmps =
				FMath::Max(0.f, BackCar->GetForwardSpeedCmps());

			const float RequiredGapCm =
				FMath::Max(1800.f, 1000.f + BackSpeedCmps * 1.7f);

			if (GapCm < RequiredGapCm)
			{
				return false;
			}
		}
	}

	return true;
}

void ATrafficCar::SetBrokenDown()
{
	EmergencyState = ETrafficEmergencyState::BrokenDown;

	if (MoveComp)
	{
		MoveComp->SetThrottleInput(0.f);
		MoveComp->SetBrakeInput(1.f);
		MoveComp->SetHandbrakeInput(true);
	}

	TargetSpeedKmh = 0.f;
	SmoothedTargetSpeedCmps = 0.f;

	if (SplineActor && SplineActor->Spline && GetWorld())
	{
		const float MyS = GetCachedDistanceAlongSpline(SplineActor->Spline);

		if (UGameInstance* GI = GetWorld()->GetGameInstance())
		{
			if (URoadNetworkSubsystem* Net = GI->GetSubsystem<URoadNetworkSubsystem>())
			{
				Net->RegisterObstacle(
					this,
					SplineActor,
					MyS,
					VehicleLengthCm * 0.7f,
					700.f
				);
			}
		}
	}
}

void ATrafficCar::SetEmergencyVehicleTarget(ATrafficCar* BrokenCar)
{
	if (!BrokenCar || !BrokenCar->SplineActor || !BrokenCar->SplineActor->Spline)
	{
		return;
	}

	EmergencyTargetCar = BrokenCar;
	EmergencyTargetLane = BrokenCar->SplineActor;

	EmergencyTargetS =
		BrokenCar->GetCachedDistanceAlongSpline(EmergencyTargetLane->Spline);

	bIsEmergencyVehicle = true;

	MaxSpeedKmh = 55.f;
	SpeedLimitKmh = 55.f;
	MinSpeedKmh = 8.f;
	bEnableLaneChange = false;
}

void ATrafficCar::SetEmergencyCorridorActive(bool bActive)
{
	if (bActive && !bEmergencyCorridorActive)
	{
		bStoredLaneChangeEnabledBeforeEmergency = bEnableLaneChange;
		NormalLaneCenterOffsetCm = LaneCenterOffsetCm;
		StoredMaxSpeedKmhBeforeEmergency = MaxSpeedKmh;
	}

	bEmergencyCorridorActive = bActive;

	if (!bActive)
	{
		bEnableLaneChange = bStoredLaneChangeEnabledBeforeEmergency;
		MaxSpeedKmh = StoredMaxSpeedKmhBeforeEmergency;
	}
}

void ATrafficCar::ApplyEmergencyCorridorBehaviour(float DeltaTime)
{
	if (!SplineActor || bIsEmergencyVehicle)
	{
		return;
	}

	float TargetOffset = 0.f;

	if (SplineActor->LaneSide == ETrafficLaneSide::LeftMost)
	{
		TargetOffset = -EmergencyPullAsideOffsetCm;
	}
	else if (SplineActor->LaneSide == ETrafficLaneSide::RightMost)
	{
		TargetOffset = EmergencyPullAsideOffsetCm;
	}
	else
	{
		TargetOffset = 0.f;
	}

	LaneCenterOffsetCm = FMath::FInterpTo(
		LaneCenterOffsetCm,
		TargetOffset,
		DeltaTime,
		1.8f
	);

	MaxSpeedKmh = FMath::Min(MaxSpeedKmh, EmergencyCorridorSpeedKmh);
	bEnableLaneChange = false;
}
