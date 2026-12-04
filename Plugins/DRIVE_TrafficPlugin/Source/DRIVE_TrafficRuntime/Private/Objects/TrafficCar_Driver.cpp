// ATrafficCar -- Perfiles de conductor (UTrafficDriverProfile).
// (TrafficCar.cpp se dividio por areas; todos los ficheros implementan la misma clase.)

#include "Objects/TrafficCar.h"
#include "Objects/TrafficDriverProfile.h"
#include "Subsystems/TrafficSettings.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarTrafficDriverPopulation(
	TEXT("traffic.Driver.Population"),
	-1,
	TEXT("Conductores variados (velocidad, distancia, huecos, reaccion) en coches sin perfiles propios. ")
	TEXT("-1 = segun Project Settings > DRIVE Traffic, 0 = todos iguales, 1 = variados. Se aplica al activar cada coche."),
	ECVF_Default);

namespace
{
	float RollInterval(const FFloatInterval& Range)
	{
		const float Lo = FMath::Max(0.01f, FMath::Min(Range.Min, Range.Max));
		const float Hi = FMath::Max(0.01f, FMath::Max(Range.Min, Range.Max));
		return FMath::FRandRange(Lo, Hi);
	}

	/** Tiempo (s): 0 permitido (sin retraso). */
	float RollTimeInterval(const FFloatInterval& Range)
	{
		const float Lo = FMath::Max(0.f, FMath::Min(Range.Min, Range.Max));
		const float Hi = FMath::Max(0.f, FMath::Max(Range.Min, Range.Max));
		return FMath::FRandRange(Lo, Hi);
	}

	/** N(0,1) (Box-Muller). */
	float RandNormal()
	{
		const float U1 = FMath::Max(1.0e-6f, FMath::FRand());
		const float U2 = FMath::FRand();
		return FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * PI * U2);
	}

	/** Rasgo correlacionado con la decision Z del conductor. Sign = +1 si el decidido tiene el rasgo mas alto. */
	float RollTrait(const FTrafficDriverTraitDistribution& D, float Z, float Rho, float Sign)
	{
		const float X = Sign * Rho * Z + FMath::Sqrt(FMath::Max(0.f, 1.f - Rho * Rho)) * RandNormal();
		const float V = D.bLogNormal ? D.Mean * FMath::Exp(D.StdDev * X) : D.Mean + D.StdDev * X;
		return FMath::Clamp(V, FMath::Min(D.Min, D.Max), FMath::Max(D.Min, D.Max));
	}

	UTrafficDriverProfile* PickWeightedProfile(const TArray<TObjectPtr<UTrafficDriverProfile>>& Profiles)
	{
		float TotalWeight = 0.f;
		for (const UTrafficDriverProfile* P : Profiles)
		{
			if (P)
			{
				TotalWeight += FMath::Max(0.f, P->SelectionWeight);
			}
		}

		if (TotalWeight <= KINDA_SMALL_NUMBER)
		{
			return nullptr;
		}

		float Pick = FMath::FRandRange(0.f, TotalWeight);
		UTrafficDriverProfile* Last = nullptr;

		for (UTrafficDriverProfile* P : Profiles)
		{
			if (!P || P->SelectionWeight <= 0.f)
			{
				continue;
			}

			Last = P;
			Pick -= P->SelectionWeight;
			if (Pick <= 0.f)
			{
				return P;
			}
		}

		return Last;
	}
}

void ATrafficCar::CaptureDriverBaseTunables()
{
	if (DriverBase.bCaptured)
	{
		return;
	}

	DriverBase.bCaptured = true;
	DriverBase.IDM_MaxAccelCmps2 = IDM_MaxAccelCmps2;
	DriverBase.IDM_ComfortableDecelCmps2 = IDM_ComfortableDecelCmps2;
	DriverBase.Normal_T_Front = Normal_T_Front;
	DriverBase.Normal_T_Back = Normal_T_Back;
	DriverBase.Normal_T_Merge = Normal_T_Merge;
	DriverBase.LaneChangeDuration = LaneChangeDuration;
	DriverBase.LaneChangeCooldownSec = LaneChangeCooldownSec;
}

void ATrafficCar::RandomizeDriverProfile()
{
	// Conductor nuevo: sin arranque pendiente del anterior.
	StartHeldSinceSec = -1.f;
	StartGoAtSec = -1.f;
	bStartPrevLeaderBlocking = false;
	bStartPrevWaitingAtLine = false;

	if (UTrafficDriverProfile* Profile = PickWeightedProfile(DriverProfiles))
	{
		ApplyDriverProfile(Profile);
		return;
	}

	const int32 CVar = CVarTrafficDriverPopulation.GetValueOnGameThread();
	const UTrafficSettings* Settings = UTrafficSettings::Get();
	const bool bPopulation = CVar >= 0 ? CVar > 0 : (Settings && Settings->bEnableDriverPopulation);
	if (bPopulation)
	{
		ApplyPopulationDriver();
	}
	else
	{
		ApplyDriverProfile(nullptr);
	}
}

void ATrafficCar::ApplyPopulationDriver()
{
	const UTrafficSettings* S = UTrafficSettings::Get();
	if (!S)
	{
		ApplyDriverProfile(nullptr);
		return;
	}

	ActiveDriverProfile = nullptr;
	bPopulationDriver = true;
	DriverRolled = FDriverRolledFactors();

	// Decision comun: el decidido va algo mas rapido, deja menos distancia, arranca y frena con mas brio, toma las
	// curvas algo mas rapido, acepta huecos mas cortos y reacciona antes. Cada rasgo tiene ademas su parte propia.
	const float Z = RandNormal();
	const float Rho = FMath::Clamp(S->DriverTraitCorrelation, 0.f, 1.f);
	DriverRolled.Decisiveness = Z;
	DriverRolled.SpeedVsLimit = RollTrait(S->SpeedVsLimit, Z, Rho, +1.f);
	DriverRolled.Headway = RollTrait(S->Headway, Z, Rho, -1.f);
	DriverRolled.MaxAccel = RollTrait(S->MaxAccel, Z, Rho, +1.f);
	DriverRolled.ComfortDecel = RollTrait(S->ComfortDecel, Z, Rho, +1.f);
	DriverRolled.CurveLatAccel = RollTrait(S->CurveLateralAccel, Z, Rho, +1.f);
	DriverRolled.CriticalGap = RollTrait(S->CriticalGap, Z, Rho, -1.f);
	DriverRolled.StartReactionSec = RollTrait(S->StartReactionSec, Z, Rho, -1.f);
	// Cambio de carril: huecos aceptados como en cruces y glorietas.
	DriverRolled.LaneChangeGap = DriverRolled.CriticalGap;

	ApplyDriverFactors();
}

void ATrafficCar::ApplyDriverProfile(UTrafficDriverProfile* Profile)
{
	ActiveDriverProfile = Profile;
	bPopulationDriver = false;

	DriverRolled = FDriverRolledFactors();

	if (Profile)
	{
		DriverRolled.Speed = RollInterval(Profile->DesiredSpeedFactor);
		DriverRolled.Headway = RollInterval(Profile->HeadwayFactor);
		DriverRolled.MaxAccel = RollInterval(Profile->MaxAccelFactor);
		DriverRolled.ComfortDecel = RollInterval(Profile->ComfortDecelFactor);
		DriverRolled.LaneChangeGap = RollInterval(Profile->LaneChangeGapFactor);
		DriverRolled.LaneChangeDuration = RollInterval(Profile->LaneChangeDurationFactor);
		DriverRolled.LaneChangeCooldown = RollInterval(Profile->LaneChangeCooldownFactor);
		DriverRolled.SpeedVsLimit = RollInterval(Profile->SpeedVsLimitFactor);
		DriverRolled.CurveLatAccel = RollInterval(Profile->CurveLateralAccelFactor);
		DriverRolled.CriticalGap = RollInterval(Profile->CriticalGapFactor);
		DriverRolled.StartReactionSec = RollTimeInterval(Profile->StartReactionSec);
	}

	ApplyDriverFactors();
}

float ATrafficCar::ApplyStartReactionDelay(float DesiredCmps, float CurrentCmps, bool bWaitingAtLine)
{
	const UWorld* W = GetWorld();
	const float Reaction = DriverRolled.StartReactionSec;
	if (!W || Reaction <= 0.f)
	{
		return DesiredCmps;
	}
	const float Now = W->GetTimeSeconds();

	// Lo que le tiene parado: el de delante, cerca y parado (cola), o la linea de un ceda, stop o glorieta sin permiso.
	bool bLeaderBlocking = false;
	if (const ATrafficCar* Leader = VehicleLeader)
	{
		const float CenterGapCm = FVector::Dist2D(Leader->GetActorLocation(), GetActorLocation())
			- 0.5f * VehicleLengthCm - Leader->GetRearHalfLengthCm();
		bLeaderBlocking = CenterGapCm < 800.f && Leader->GetForwardSpeedCmps() < 50.f;
	}
	const bool bPrevLeaderBlocking = bStartPrevLeaderBlocking;
	const bool bPrevWaitingAtLine = bStartPrevWaitingAtLine;
	bStartPrevLeaderBlocking = bLeaderBlocking;
	bStartPrevWaitingAtLine = bWaitingAtLine;

	// En marcha (o maniobrando): nada que retrasar.
	if (CurrentCmps > 60.f || LaneChangeState == ELaneChangeState::Changing)
	{
		StartHeldSinceSec = -1.f;
		StartGoAtSec = -1.f;
		return DesiredCmps;
	}
	if (StartHeldSinceSec < 0.f)
	{
		StartHeldSinceSec = Now;
	}
	// Solo tras una parada de verdad (no al pasar por cero un instante).
	if (Now - StartHeldSinceSec >= 0.5f)
	{
		const UTrafficSettings* S = UTrafficSettings::Get();
		const float Anticipation = S ? FMath::Clamp(S->StartReactionAnticipation, 0.f, 1.f) : 0.4f;
		// El de delante se pone en marcha: tarda su tiempo de reaccion en darse cuenta y arrancar.
		if (bPrevLeaderBlocking && !bLeaderBlocking)
		{
			StartGoAtSec = FMath::Max(StartGoAtSec, Now + Reaction);
		}
		// Le llega el permiso en la linea: ya estaba mirando el hueco, anticipa (parte del tiempo de reaccion).
		if (bPrevWaitingAtLine && !bWaitingAtLine)
		{
			StartGoAtSec = FMath::Max(StartGoAtSec, Now + Reaction * Anticipation);
		}
	}
	if (StartGoAtSec > 0.f && Now < StartGoAtSec)
	{
		return 0.f;
	}
	return DesiredCmps;
}

void ATrafficCar::ApplyDriverFactors()
{
	// Comportamiento original exacto mientras nunca se haya usado un perfil.
	if (!ActiveDriverProfile && !bPopulationDriver && !bDriverFactorsApplied)
	{
		DriverHeadwayFactor = 1.0f;
		DriverLaneChangeAggression = 1.0f;
		DriverCooperationFactor = 1.0f;
		return;
	}

	CaptureDriverBaseTunables();
	bDriverFactorsApplied = true;

	// --- Velocidad: deshacer el factor anterior y aplicar el nuevo ---
	MaxSpeedKmh = MaxSpeedKmh / FMath::Max(0.01f, AppliedDriverSpeedFactor) * DriverRolled.Speed;
	AppliedDriverSpeedFactor = DriverRolled.Speed;
	// Conductor de la poblacion: la velocidad la marca el limite del carril x SpeedVsLimit; MaxSpeedKmh queda solo como
	// tope del vehiculo (no el maximo aleatorio del perfil de via del Blueprint).
	if (bPopulationDriver)
	{
		if (const UTrafficSettings* S = UTrafficSettings::Get())
		{
			MaxSpeedKmh = IsHeavyVehicle() ? S->HeavyVehicleMaxSpeedKmh : S->CarMaxSpeedKmh;
		}
	}

	// --- Distancia de seguridad (la aplica ComputeIDMTargetSpeed_Cmps) ---
	DriverHeadwayFactor = DriverRolled.Headway;

	// --- IDM ---
	IDM_MaxAccelCmps2 = DriverBase.IDM_MaxAccelCmps2 * DriverRolled.MaxAccel;

	// Misma condicion con la que ApplyAutoBrakingParams() realmente recalcula; si no,
	// el factor se acumularia en cada llamada.
	if (bAutoDeriveBrakingParams && MoveComp)
	{
		// Recalcula desde la fisica (fija IDM_ComfortableDecelCmps2 y el hueco minimo) y escala.
		ApplyAutoBrakingParams();
		IDM_ComfortableDecelCmps2 *= DriverRolled.ComfortDecel;
	}
	else
	{
		IDM_ComfortableDecelCmps2 = DriverBase.IDM_ComfortableDecelCmps2 * DriverRolled.ComfortDecel;
	}

	// --- Cambio de carril ---
	Normal_T_Front = DriverBase.Normal_T_Front * DriverRolled.LaneChangeGap;
	Normal_T_Back = DriverBase.Normal_T_Back * DriverRolled.LaneChangeGap;
	Normal_T_Merge = DriverBase.Normal_T_Merge * DriverRolled.LaneChangeGap;
	LaneChangeDuration = FMath::Max(0.2f, DriverBase.LaneChangeDuration * DriverRolled.LaneChangeDuration);
	LaneChangeCooldownSec = DriverBase.LaneChangeCooldownSec * DriverRolled.LaneChangeCooldown;

	// Informativo (antes fijo a 1): >1 = acepta huecos mas pequenos.
	DriverLaneChangeAggression = 1.f / FMath::Max(0.01f, DriverRolled.LaneChangeGap);
	DriverCooperationFactor = 1.0f;
}
