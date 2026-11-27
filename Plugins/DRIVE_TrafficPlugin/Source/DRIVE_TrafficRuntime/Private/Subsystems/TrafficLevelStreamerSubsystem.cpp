#include "Subsystems/TrafficLevelStreamerSubsystem.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficLevelStreamer, Log, All);

bool UTrafficLevelStreamerSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld() && Super::ShouldCreateSubsystem(Outer);
}

void UTrafficLevelStreamerSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	FString Pkg;
	if (!FParse::Value(FCommandLine::Get(), TEXT("TrafficLevel="), Pkg) || Pkg.IsEmpty())
	{
		return;
	}
	// No cargarlo dentro de si mismo (si se abre directamente el nivel de trafico).
	if (InWorld.GetOutermost()->GetName() == Pkg)
	{
		return;
	}
	LoadTrafficLevel(Pkg);
}

bool UTrafficLevelStreamerSubsystem::LoadTrafficLevel(const FString& LevelPackage)
{
	UWorld* World = GetWorld();
	if (!World || Loaded)
	{
		return false;
	}
	if (!FPackageName::DoesPackageExist(LevelPackage))
	{
		UE_LOG(LogTrafficLevelStreamer, Error, TEXT("No existe el nivel de trafico %s"), *LevelPackage);
		return false;
	}
	bool bOk = false;
	Loaded = ULevelStreamingDynamic::LoadLevelInstance(World, LevelPackage, FVector::ZeroVector, FRotator::ZeroRotator, bOk);
	UE_LOG(LogTrafficLevelStreamer, Display, TEXT("Nivel de trafico %s %s sobre %s"), *LevelPackage,
		bOk ? TEXT("cargado") : TEXT("NO cargado"), *World->GetOutermost()->GetName());
	return bOk;
}
