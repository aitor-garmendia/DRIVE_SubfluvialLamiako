#include "Subsystems/TrafficEnvironmentSubsystem.h"
#include "Components/DirectionalLightComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "UObject/UObjectIterator.h"

static TAutoConsoleVariable<float> CVarTrafficSunElevationOverride(
	TEXT("traffic.Env.SunElevationOverride"), -1000.f,
	TEXT("Pruebas: altura del sol (grados) que ven los faros automaticos en lugar de la del cielo. -1000 = la del cielo."),
	ECVF_Default);

TStatId UTrafficEnvironmentSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficEnvironmentSubsystem, STATGROUP_Tickables);
}

bool UTrafficEnvironmentSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

float UTrafficEnvironmentSubsystem::GetSunElevationDeg(const UWorld* World)
{
	const UTrafficEnvironmentSubsystem* S = World ? World->GetSubsystem<UTrafficEnvironmentSubsystem>() : nullptr;
	return S ? S->SunElevationDeg : 90.f;
}

void UTrafficEnvironmentSubsystem::Tick(float DeltaTime)
{
	Timer -= DeltaTime;
	if (Timer > 0.f)
	{
		return;
	}
	Timer = 1.f;
	UpdateSun();
}

void UTrafficEnvironmentSubsystem::UpdateSun()
{
	const float Override = CVarTrafficSunElevationOverride.GetValueOnGameThread();
	if (Override > -999.f)
	{
		SunElevationDeg = Override;
		return;
	}
	const UWorld* W = GetWorld();
	const UDirectionalLightComponent* Best = nullptr;
	bool bBestIsSun = false;
	float BestIntensity = -1.f;
	for (TObjectIterator<UDirectionalLightComponent> It; It; ++It)
	{
		const UDirectionalLightComponent* L = *It;
		if (!L || L->GetWorld() != W || !L->IsRegistered() || !L->IsVisible() || L->IsTemplate())
		{
			continue;
		}
		// Preferencia: la que hace de sol de la atmosfera; entre iguales, la mas intensa.
		const bool bIsSun = L->IsUsedAsAtmosphereSunLight();
		if (!Best || (bIsSun && !bBestIsSun) || (bIsSun == bBestIsSun && L->Intensity > BestIntensity))
		{
			Best = L;
			bBestIsSun = bIsSun;
			BestIntensity = L->Intensity;
		}
	}
	if (!Best)
	{
		SunElevationDeg = 90.f;
		return;
	}
	// GetDirection apunta del sol a la escena: de dia baja (Z negativa).
	const FVector Dir = Best->GetDirection().GetSafeNormal();
	SunElevationDeg = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(-Dir.Z, -1.f, 1.f)));
	if (!bLoggedSun)
	{
		bLoggedSun = true;
		UE_LOG(LogTemp, Log, TEXT("TRAFFIC_ENV sol: %s, altura %.1f grados"), *Best->GetPathName(), SunElevationDeg);
	}
}
