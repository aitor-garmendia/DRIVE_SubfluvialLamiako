#include "Components/TrafficVehicleLightsComponent.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/TrafficRoundaboutController.h"
#include "ChaosVehicleMovementComponent.h"
#include "HAL/IConsoleManager.h"
#include "ProfilingDebugging/CsvProfiler.h"
CSV_DECLARE_CATEGORY_EXTERN(TrafficAI);
#include "Subsystems/TrafficEnvironmentSubsystem.h"

static int32 GTrafficHeadlights = 0;
static FAutoConsoleVariableRef CVarTrafficHeadlights(
	TEXT("traffic.Lights.Headlights"),
	GTrafficHeadlights,
	TEXT("Faros y pilotos de posicion del trafico. 0 = apagados (solo luz diurna), 1 = encendidos."));

static int32 GTrafficAutoHeadlights = 1;
static FAutoConsoleVariableRef CVarTrafficAutoHeadlights(
	TEXT("traffic.Lights.Auto"),
	GTrafficAutoHeadlights,
	TEXT("Faros automaticos del trafico: en tuneles y de noche. 0 = solo el interruptor global."));

const FName UTrafficVehicleLightsComponent::VisualTag(TEXT("TrafficVisual"));

namespace TrafficLightsCPD
{
	enum : int32 { Tail = 0, Brake = 1, IndL = 2, IndR = 3, Head = 4, Phase = 5 };
}

namespace
{
	int32 SideOfTurn(EIntersectionTurnType T)
	{
		return T == EIntersectionTurnType::Left ? -1 : (T == EIntersectionTurnType::Right ? 1 : 0);
	}

	/** La siguiente salida de la glorieta desde FromS (en el sentido del anillo) es MyExit y esta a menos de MaxCm. */
	bool IsNextRoundaboutExit(const ATrafficRoundaboutController* RC, float FromS, const ASplineRoad* MyExit, float MaxCm)
	{
		if (!RC || !RC->RingLane || !RC->RingLane->Spline || !MyExit)
		{
			return false;
		}
		const float Len = RC->RingLane->Spline->GetSplineLength();
		if (Len <= KINDA_SMALL_NUMBER)
		{
			return false;
		}
		auto Ahead = [Len](float From, float To)
		{
			const float D = FMath::Fmod(To - From, Len);
			return D < 0.f ? D + Len : D;
		};
		const float MyExitS = RC->GetExitSForExitLane(MyExit);
		if (MyExitS < 0.f)
		{
			return false;
		}
		const float MyD = Ahead(FromS, MyExitS);
		if (MyD > MaxCm)
		{
			return false;
		}
		for (const FRoundaboutExit& E : RC->Exits)
		{
			if (!E.ExitLane || E.ExitLane == MyExit)
			{
				continue;
			}
			const float ES = RC->GetExitSForExitLane(E.ExitLane);
			if (ES >= 0.f && Ahead(FromS, ES) < MyD)
			{
				return false; // aun queda otra salida antes de la mia
			}
		}
		return true;
	}
}

UTrafficVehicleLightsComponent::UTrafficVehicleLightsComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	bAutoActivate = true;
}

void UTrafficVehicleLightsComponent::SetGlobalHeadlights(bool bOn)
{
	GTrafficHeadlights = bOn ? 1 : 0;
}

bool UTrafficVehicleLightsComponent::AreGlobalHeadlightsOn()
{
	return GTrafficHeadlights != 0;
}

void UTrafficVehicleLightsComponent::BeginPlay()
{
	Super::BeginPlay();

	Car = Cast<ATrafficCar>(GetOwner());
	TargetMeshes.Reset();
	if (AActor* Owner = GetOwner())
	{
		// Mallas marcadas (carroceria Nanite, transparentes...): todas reciben las luces.
		TArray<UPrimitiveComponent*> Prims;
		Owner->GetComponents<UPrimitiveComponent>(Prims);
		for (UPrimitiveComponent* P : Prims)
		{
			if (P && P->ComponentHasTag(VisualTag))
			{
				TargetMeshes.Add(P);
			}
		}
	}
	if (TargetMeshes.Num() == 0)
	{
		UPrimitiveComponent* Skel = Car.IsValid() ? Car->GetMesh() : nullptr;
		if (!Skel && GetOwner())
		{
			Skel = GetOwner()->FindComponentByClass<USkeletalMeshComponent>();
		}
		if (Skel)
		{
			TargetMeshes.Add(Skel);
		}
	}

	SetComponentTickInterval(1.f / FMath::Max(UpdateRateHz, 1.f));

	if (TargetMeshes.Num() > 0)
	{
		// Fase de parpadeo distinta por coche, la misma en todas sus mallas (se reajusta al poner el intermitente para
		// que empiece encendido).
		SetCPD(CustomDataBaseIndex + TrafficLightsCPD::Phase, FMath::FRand());
	}
	RefreshNow();
}

void UTrafficVehicleLightsComponent::RefreshNow()
{
	// Coche recien colocado o reciclado: sin historia de velocidad ni freno retenido.
	PrevTimeSec = -1.f;
	SmoothedAccelCmps2 = 0.f;
	BrakeOnUntilSec = -1.f;
	TunnelHoldUntilSec = -1.f;
	bNightOn = false;
	bAutoRandomized = false; // otro conductor (coche reciclado)
	if (TargetMeshes.Num() > 0)
	{
		ApplyState(ComputeState(), true);
	}
}

void UTrafficVehicleLightsComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	CSV_SCOPED_TIMING_STAT(TrafficAI, LightsTick);
	if (TargetMeshes.Num() == 0 || !Car.IsValid())
	{
		return;
	}
	ApplyState(ComputeState(), false);
}

int32 UTrafficVehicleLightsComponent::ComputeTurnSide() const
{
	const ATrafficCar* C = Car.Get();
	if (!C || !C->SplineActor || !C->SplineActor->Spline)
	{
		return 0;
	}
	const ASplineRoad* Lane = C->SplineActor;

	// 1) Cambio de carril: lado del carril destino respecto al coche.
	const ASplineRoad* TargetLane = C->PendingTargetLane;
	if (!TargetLane)
	{
		TargetLane = C->GetHighwaySignalLane(); // autovia: intermitente antes de empezar a moverse
	}
	if (!TargetLane && C->LaneChangeState == ELaneChangeState::Changing)
	{
		TargetLane = Lane; // durante la maniobra el carril actual ya es el nuevo
	}
	if (TargetLane && TargetLane->Spline && C->LaneChangeState != ELaneChangeState::Cooldown)
	{
		const FVector Loc = C->GetActorLocation();
		const FVector OnLane = TargetLane->Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World);
		const float Lateral = FVector::DotProduct(OnLane - Loc, C->GetActorRightVector());
		if (FMath::Abs(Lateral) > LaneChangeSideThresholdCm)
		{
			return Lateral > 0.f ? 1 : -1;
		}
	}

	// Antelacion: unos segundos a la velocidad actual, con un minimo en metros (parado en la linea sigue puesto).
	const float SpeedCms = FMath::Max(0.f, C->GetForwardSpeedKmh() / 0.036f);
	const float LeadCm = FMath::Max(IndicatorMinLeadCm, IndicatorLeadSec * SpeedCms);

	// 2) Giro en cruce. Durante el giro el coche ya esta en el carril de salida (cambia en la linea) y antes se apagaba
	//    justo al empezar a girar; ahora sigue puesto hasta enderezar (IsIntersectionTurnActive).
	if (C->IsIntersectionTurnActive())
	{
		return SideOfTurn(C->GetTurnTypeBetween(C->IntersectionTurnFromLane.Get(), C->IntersectionTurnLane.Get()));
	}
	if (Lane->bIsIntersectionApproach && C->DesiredExitRoad && C->GetDistanceToIntersection() <= LeadCm)
	{
		return SideOfTurn(C->GetTurnTypeBetween(Lane, C->DesiredExitRoad));
	}

	// 3) Glorieta (un carril): derecho desde que la siguiente salida es la mia; al entrar solo si es la primera. Antes
	//    se encendia al pasar ya al carril de salida (tarde) y seguia hasta el final de ese carril.
	if (Lane->bIsRoundaboutExit)
	{
		return (C->RoundaboutDriveState == ERoundaboutDriveState::Leaving &&
			C->GetCachedDistanceAlongSpline(Lane->Spline) < IndicatorCancelAfterExitCm) ? 1 : 0;
	}
	const ATrafficRoundaboutController* RC = C->ActiveRoundaboutController;
	if (RC && C->DesiredRoundaboutExitRoad)
	{
		float FromS = -1.f;
		if (Lane->bIsRoundaboutRing)
		{
			FromS = C->GetCachedDistanceAlongSpline(Lane->Spline);
		}
		else if (Lane->bIsRoundaboutApproach && C->GetDistanceToIntersection() <= LeadCm)
		{
			FromS = RC->GetEntrySForApproach(Lane);
		}
		if (FromS >= 0.f && IsNextRoundaboutExit(RC, FromS, C->DesiredRoundaboutExitRoad, RoundaboutExitSignalMaxCm))
		{
			return 1;
		}
	}
	return 0;
}

bool UTrafficVehicleLightsComponent::IsTunnelAhead(const ATrafficCar* C, float AheadCm) const
{
	const ASplineRoad* Lane = C ? C->SplineActor : nullptr;
	if (!Lane || !Lane->Spline)
	{
		return false;
	}
	const float S = C->GetCachedDistanceAlongSpline(Lane->Spline);
	if (Lane->TunnelRangesS.Num() > 0 && Lane->IsTunnelBetween(S, S + AheadCm))
	{
		return true;
	}
	// La boca puede estar en el carril siguiente.
	const float Rest = S + AheadCm - Lane->Spline->GetSplineLength();
	if (Rest > 0.f)
	{
		for (const ASplineRoad* N : Lane->NextRoads)
		{
			if (N && N->TunnelRangesS.Num() > 0 && N->IsTunnelBetween(0.f, Rest))
			{
				return true;
			}
		}
	}
	return false;
}

UTrafficVehicleLightsComponent::FLightState UTrafficVehicleLightsComponent::ComputeState()
{
	FLightState S;
	const ATrafficCar* C = Car.Get();
	const UWorld* W = GetWorld();
	if (!C || !W)
	{
		return S;
	}

	if (!bAutoRandomized)
	{
		bAutoRandomized = true;
		MyNightThresholdDeg = NightSunElevationDeg + FMath::FRandRange(-NightThresholdJitterDeg, NightThresholdJitterDeg);
		MyTunnelLeadCm = FMath::FRandRange(TunnelLeadRangeCm.X, FMath::Max(TunnelLeadRangeCm.X, TunnelLeadRangeCm.Y));
		MyTunnelHoldCm = FMath::FRandRange(TunnelHoldRangeCm.X, FMath::Max(TunnelHoldRangeCm.X, TunnelHoldRangeCm.Y));
	}
	int32 Reason = (bForceHeadlights || GTrafficHeadlights != 0) ? 1 : 0;
	if (Reason == 0 && bAutoHeadlights && GTrafficAutoHeadlights != 0)
	{
		// Tunel: encendidos desde MyTunnelLeadCm antes de la boca y hasta MyTunnelHoldCm despues de la salida (el
		// plazo se renueva mientras siga dentro; a la velocidad actual equivale a esa distancia).
		const float Now = W->GetTimeSeconds();
		if (IsTunnelAhead(C, MyTunnelLeadCm))
		{
			const float SpeedCms = FMath::Max(300.f, FMath::Abs(C->GetForwardSpeedKmh()) / 0.036f);
			TunnelHoldUntilSec = Now + MyTunnelHoldCm / SpeedCms;
			Reason = 3;
		}
		else if (Now < TunnelHoldUntilSec)
		{
			Reason = 3;
		}
		// Noche: con histeresis para no parpadear con el sol justo en el umbral.
		const float Elev = UTrafficEnvironmentSubsystem::GetSunElevationDeg(W);
		if (Elev < MyNightThresholdDeg)
		{
			bNightOn = true;
		}
		else if (Elev > MyNightThresholdDeg + 1.5f)
		{
			bNightOn = false;
		}
		if (Reason == 0 && bNightOn)
		{
			Reason = 2;
		}
	}
	HeadlightsReason = Reason;
	const bool bHeadlights = Reason != 0;
	S.Head = bHeadlights ? 1.f : DaytimeRunningLevel;
	S.Tail = bHeadlights ? 1.f : 0.f;

	// Averia / esperando grua: warning (los dos intermitentes).
	const bool bHazard = C->EmergencyState == ETrafficEmergencyState::BrokenDown ||
		C->EmergencyState == ETrafficEmergencyState::WaitingPolice ||
		C->EmergencyState == ETrafficEmergencyState::BeingFixed;
	if (bHazard)
	{
		S.IndL = S.IndR = 1.f;
		return S;
	}

	// Freno: pedal pisado (entrada real del vehiculo; SmoothedBrakeInput no se escribe en ningun sitio y la luz solo
	// se encendia parado), parado, o deceleracion fuerte. Con un tiempo minimo encendida para no parpadear.
	const float Now = W->GetTimeSeconds();
	const float SpeedCms = C->GetForwardSpeedKmh() / 0.036f;
	if (PrevTimeSec >= 0.f && Now > PrevTimeSec + KINDA_SMALL_NUMBER)
	{
		const float A = (SpeedCms - PrevSpeedCms) / (Now - PrevTimeSec);
		SmoothedAccelCmps2 = FMath::Lerp(SmoothedAccelCmps2, A, 0.5f);
	}
	PrevTimeSec = Now;
	PrevSpeedCms = SpeedCms;

	float BrakeInput = 0.f;
	if (UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(C->GetVehicleMovementComponent()))
	{
		BrakeInput = MC->GetBrakeInput();
	}
	const bool bStopped = FMath::Abs(SpeedCms) < StoppedSpeedKmh / 0.036f;
	const bool bHardDecel = SpeedCms > 100.f && SmoothedAccelCmps2 < -BrakeLightDecelCmps2;
	if (BrakeInput > BrakeOnThreshold || bStopped || bHardDecel)
	{
		BrakeOnUntilSec = Now + BrakeLightMinOnSec;
	}
	S.Brake = Now < BrakeOnUntilSec ? 1.f : 0.f;

	const int32 Side = ComputeTurnSide();
	S.IndL = Side < 0 ? 1.f : 0.f;
	S.IndR = Side > 0 ? 1.f : 0.f;
	return S;
}

void UTrafficVehicleLightsComponent::ApplyState(const FLightState& S, bool bForce)
{
	if (TargetMeshes.Num() == 0 || (!bForce && bHasApplied && S == Current))
	{
		return; // sin cambios: no se toca el render state
	}
	const int32 B = CustomDataBaseIndex;

	// Intermitente que se acaba de poner (o cambia de lado): fase para que el primer destello salga ya encendido. El
	// material enciende con frac(Time * BlinkHz + Fase) >= 0,5.
	const bool bIndNow = S.IndL > 0.5f || S.IndR > 0.5f;
	const bool bIndChanged = !bHasApplied || S.IndL != Current.IndL || S.IndR != Current.IndR;
	if (bIndNow && bIndChanged && GetWorld())
	{
		// Mismo reloj que el nodo Time del material (GetTimeSeconds, se para con la pausa); +0,02 de margen de redondeo.
		const float Phase = FMath::Frac(0.52f - FMath::Frac(GetWorld()->GetTimeSeconds() * BlinkHz));
		SetCPD(B + TrafficLightsCPD::Phase, Phase);
	}

	SetCPD(B + TrafficLightsCPD::Tail, S.Tail);
	SetCPD(B + TrafficLightsCPD::Brake, S.Brake);
	SetCPD(B + TrafficLightsCPD::IndL, S.IndL);
	SetCPD(B + TrafficLightsCPD::IndR, S.IndR);
	SetCPD(B + TrafficLightsCPD::Head, S.Head);
	Current = S;
	bHasApplied = true;
}

void UTrafficVehicleLightsComponent::SetCPD(int32 Index, float Value)
{
	for (UPrimitiveComponent* M : TargetMeshes)
	{
		if (M)
		{
			M->SetCustomPrimitiveDataFloat(Index, Value);
		}
	}
}
