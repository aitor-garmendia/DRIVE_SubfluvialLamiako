#include "Benchmark/TrafficBenchmarkActor.h"

#include "Components/BillboardComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

ATrafficBenchmarkActor::ATrafficBenchmarkActor()
{
	PrimaryActorTick.bCanEverTick = false;

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

#if WITH_EDITORONLY_DATA
	if (UBillboardComponent* Sprite = CreateEditorOnlyDefaultSubobject<UBillboardComponent>(TEXT("Sprite")))
	{
		Sprite->SetupAttachment(RootComponent);
	}
#endif
}

void ATrafficBenchmarkActor::BeginPlay()
{
	Super::BeginPlay();

	const TCHAR* Cmd = FCommandLine::Get();
	if (FParse::Param(Cmd, TEXT("TrafficPlay")))
	{
		bPlayOnly = true;
		bAutoStart = true;
	}
	int32 CarsFromCmd = 0;
	if (FParse::Value(Cmd, TEXT("TrafficCars="), CarsFromCmd) && CarsFromCmd > 0)
	{
		NumCars = FMath::Clamp(CarsFromCmd, 1, 5000);
	}

	if (bAutoStart)
	{
		StartBenchmark();
	}
}

void ATrafficBenchmarkActor::StartBenchmark()
{
#if !UE_BUILD_SHIPPING
	if (GEngine && GetWorld())
	{
		const FString Cmd = FString::Printf(
			TEXT("traffic.Benchmark Cars=%d Warmup=%.1f Duration=%.1f Quit=%d Play=%d"),
			NumCars, WarmupSec, DurationSec, bQuitWhenDone ? 1 : 0, bPlayOnly ? 1 : 0);
		GEngine->Exec(GetWorld(), *Cmd);
	}
#endif
}
