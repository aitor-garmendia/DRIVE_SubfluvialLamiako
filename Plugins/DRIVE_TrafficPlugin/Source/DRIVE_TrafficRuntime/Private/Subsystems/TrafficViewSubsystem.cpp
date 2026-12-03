#include "Subsystems/TrafficViewSubsystem.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Objects/SplineRoad.h"
#include "Objects/TrafficCar.h"
#include "CanvasItem.h"
#include "Debug/DebugDrawService.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Components/MeshComponent.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "SceneView.h"
#include "TextureResource.h"

static TAutoConsoleVariable<int32> CVarTrafficView(
	TEXT("traffic.View"), 0,
	TEXT("Vista de trafico: oscurece la escena y tine los coches segun su velocidad (rojo parado, verde a su velocidad)."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficViewDark(
	TEXT("traffic.View.Dark"), 0.45f,
	TEXT("Brillo de la escena en la vista de trafico (1 = normal, 0 = negro)."), ECVF_Default);

TStatId UTrafficViewSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficViewSubsystem, STATGROUP_Tickables);
}

bool UTrafficViewSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTrafficViewSubsystem::SetTrafficViewEnabled(bool bEnabled)
{
	CVarTrafficView->Set(bEnabled ? 1 : 0, ECVF_SetByConsole);
}

bool UTrafficViewSubsystem::IsTrafficViewEnabled()
{
	return CVarTrafficView.GetValueOnGameThread() != 0;
}

void UTrafficViewSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (FParse::Param(FCommandLine::Get(), TEXT("TrafficView")))
	{
		SetTrafficViewEnabled(true);
	}
	DrawHandle = UDebugDrawService::Register(TEXT("Game"), FDebugDrawDelegate::CreateUObject(this, &UTrafficViewSubsystem::DrawView));
}

void UTrafficViewSubsystem::Deinitialize()
{
	StopView();
	UDebugDrawService::Unregister(DrawHandle);
	DrawHandle.Reset();
	Volume = nullptr;
	Material = nullptr;
	Super::Deinitialize();
}

FLinearColor UTrafficViewSubsystem::SpeedColor(float Ratio)
{
	const FLinearColor Red(1.f, 0.05f, 0.05f), Yellow(1.f, 0.85f, 0.05f), Green(0.1f, 1.f, 0.25f);
	const float R = FMath::Clamp(Ratio, 0.f, 1.f);
	return R < 0.5f ? FMath::Lerp(Red, Yellow, R * 2.f) : FMath::Lerp(Yellow, Green, (R - 0.5f) * 2.f);
}

float UTrafficViewSubsystem::SpeedRatio(const ATrafficCar& Car)
{
	const float Kmh = FMath::Abs(Car.GetForwardSpeedKmh());
	float Limit = 50.f;
	if (const ASplineRoad* Road = Car.SplineActor)
	{
		if (Road->Spline && Road->bOverrideSpeedLimit)
		{
			Limit = Road->GetSpeedLimitAtDistance(Car.GetCachedDistanceAlongSpline(Road->Spline));
		}
	}
	return Kmh < 1.f ? 0.f : Kmh / FMath::Max(Limit, 10.f);
}

void UTrafficViewSubsystem::StartView()
{
	UWorld* W = GetWorld();
	if (!W || bActive)
	{
		return;
	}
	bActive = true;
	// El stencil necesita r.CustomDepth 3; se deja como estaba al apagar la vista.
	if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth")))
	{
		PreviousCustomDepth = CVar->GetInt();
		CVar->Set(3, ECVF_SetByConsole);
	}
	if (!Volume)
	{
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/DRIVE_TrafficPlugin/View/M_TrafficView.M_TrafficView"));
		FActorSpawnParameters P;
		P.ObjectFlags |= RF_Transient;
		Volume = W->SpawnActor<APostProcessVolume>(P);
		if (Volume && Base)
		{
			Material = UMaterialInstanceDynamic::Create(Base, this);
			Volume->bUnbound = true;
			Volume->Priority = 1000.f;
			Volume->Settings.AddBlendable(Material, 1.f);
		}
	}
	if (Volume)
	{
		Volume->bEnabled = true;
	}
}

void UTrafficViewSubsystem::StopView()
{
	if (!bActive)
	{
		return;
	}
	bActive = false;
	if (Volume)
	{
		Volume->bEnabled = false;
	}
	for (const TPair<TWeakObjectPtr<ATrafficCar>, int32>& Pair : Stencils)
	{
		if (ATrafficCar* Car = Pair.Key.Get())
		{
			SetCarStencil(*Car, 0);
		}
	}
	Stencils.Reset();
	if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.CustomDepth")); CVar && PreviousCustomDepth >= 0)
	{
		CVar->Set(PreviousCustomDepth, ECVF_SetByConsole);
		PreviousCustomDepth = -1;
	}
}

void UTrafficViewSubsystem::SetCarStencil(ATrafficCar& Car, int32 Value)
{
	TInlineComponentArray<UMeshComponent*> Meshes(&Car);
	for (UMeshComponent* M : Meshes)
	{
		M->SetRenderCustomDepth(Value > 0);
		M->SetCustomDepthStencilValue(Value);
	}
}

void UTrafficViewSubsystem::TintCars()
{
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry)
	{
		return;
	}
	for (ATrafficCar* Car : Registry->GetActiveCars())
	{
		if (!IsValid(Car))
		{
			continue;
		}
		// 2..252 en 25 escalones: el material lee velocidad = (stencil - 2) / 250.
		const int32 Value = 2 + FMath::RoundToInt(FMath::Clamp(SpeedRatio(*Car), 0.f, 1.f) * 25.f) * 10;
		int32& Old = Stencils.FindOrAdd(Car, -1);
		if (Old != Value)
		{
			Old = Value;
			SetCarStencil(*Car, Value);
		}
	}
	for (auto It = Stencils.CreateIterator(); It; ++It)
	{
		if (!It.Key().IsValid())
		{
			It.RemoveCurrent();
		}
	}
}

void UTrafficViewSubsystem::Tick(float DeltaTime)
{
	if (!IsTrafficViewEnabled())
	{
		StopView();
		return;
	}
	StartView();
	if (Material)
	{
		Material->SetScalarParameterValue(TEXT("Dark"), FMath::Clamp(CVarTrafficViewDark.GetValueOnGameThread(), 0.f, 1.f));
	}
	TintCars();
}

void UTrafficViewSubsystem::DrawView(UCanvas* Canvas, APlayerController* PC)
{
	if (!IsTrafficViewEnabled() || !Canvas || !Canvas->Canvas || !Canvas->SceneView || !Canvas->SceneView->Family
		|| !Canvas->SceneView->Family->Scene || Canvas->SceneView->Family->Scene->GetWorld() != GetWorld())
	{
		return;
	}
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry)
	{
		return;
	}
	int32 NumCars = 0, NumStopped = 0, NumSlow = 0;
	float SumKmh = 0.f;

	for (ATrafficCar* Car : Registry->GetActiveCars())
	{
		if (!IsValid(Car) || Car->IsHidden())
		{
			continue;
		}
		const float Kmh = FMath::Abs(Car->GetForwardSpeedKmh());
		const float Ratio = SpeedRatio(*Car);
		++NumCars;
		SumKmh += Kmh;
		NumStopped += Kmh < 1.f ? 1 : 0;
		NumSlow += Kmh >= 1.f && Ratio < 0.4f ? 1 : 0;

	}

	// Leyenda
	const float X = 24.f, Y = Canvas->ClipY - 96.f, W = 220.f, H = 12.f;
	FCanvasTileItem Back(FVector2D(X - 10.f, Y - 12.f), GWhiteTexture, FVector2D(W + 20.f, 84.f), FLinearColor(0.f, 0.f, 0.f, 0.55f));
	Back.BlendMode = SE_BLEND_Translucent;
	Canvas->Canvas->DrawItem(Back);
	constexpr int32 Steps = 44;
	for (int32 i = 0; i < Steps; ++i)
	{
		FCanvasTileItem Tile(FVector2D(X + W * i / Steps, Y), GWhiteTexture, FVector2D(W / Steps + 1.f, H), SpeedColor((i + 0.5f) / Steps));
		Canvas->Canvas->DrawItem(Tile);
	}
	UFont* Font = GEngine->GetSmallFont();
	const auto Text = [Canvas, Font](const FString& S, float TX, float TY)
	{
		FCanvasTextItem T(FVector2D(TX, TY), FText::FromString(S), Font, FLinearColor::White);
		Canvas->Canvas->DrawItem(T);
	};
	Text(TEXT("Parado"), X, Y + 16.f);
	Text(TEXT("A su velocidad"), X + W - 92.f, Y + 16.f);
	Text(FString::Printf(TEXT("%d coches   %d parados   %d lentos"), NumCars, NumStopped, NumSlow), X, Y + 34.f);
	Text(FString::Printf(TEXT("Media %.0f km/h"), NumCars > 0 ? SumKmh / NumCars : 0.f), X, Y + 50.f);
}
