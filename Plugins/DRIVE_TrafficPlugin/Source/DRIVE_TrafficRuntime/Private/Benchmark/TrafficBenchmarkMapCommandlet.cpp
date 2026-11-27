// Commandlet que genera el nivel /Game/TrafficSystem/Benchmark/TrafficBenchmarkMap.
//
//   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficBenchmarkMap
//
// El nivel solo contiene un ATrafficBenchmarkActor (la autovia, el suelo y las luces se generan
// al darle a Play) y fuerza GameModeBase para volar libremente con el DefaultPawn.

#include "TrafficBenchmarkMapCommandlet.h"
#include "Benchmark/TrafficBenchmarkActor.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

UTrafficBenchmarkMapCommandlet::UTrafficBenchmarkMapCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

int32 UTrafficBenchmarkMapCommandlet::Main(const FString& Params)
{
#if !WITH_EDITOR
	UE_LOG(LogTemp, Error, TEXT("TrafficBenchmarkMap solo funciona en el editor"));
	return 1;
#else
	const FString PackageName = TEXT("/Game/TrafficSystem/Benchmark/TrafficBenchmarkMap");
	const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());

	UPackage* Package = CreatePackage(*PackageName);
	Package->FullyLoad();

	UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false, FName(TEXT("TrafficBenchmarkMap")), Package);
	if (!World)
	{
		UE_LOG(LogTemp, Error, TEXT("No se pudo crear el mundo"));
		return 1;
	}
	World->SetFlags(RF_Public | RF_Standalone);

	if (AWorldSettings* WS = World->GetWorldSettings())
	{
		WS->DefaultGameMode = AGameModeBase::StaticClass();
	}

	FActorSpawnParameters P;
	P.Name = TEXT("TrafficBenchmark");
	ATrafficBenchmarkActor* Bench = World->SpawnActor<ATrafficBenchmarkActor>(FVector(101550.f, 0.f, 500.f), FRotator::ZeroRotator, P);
	if (!Bench)
	{
		UE_LOG(LogTemp, Error, TEXT("No se pudo crear ATrafficBenchmarkActor"));
		return 1;
	}

	FSavePackageArgs Args;
	Args.TopLevelFlags = RF_Public | RF_Standalone;
	Args.SaveFlags = SAVE_NoError;
	const bool bSaved = UPackage::SavePackage(Package, World, *Filename, Args);

	World->DestroyWorld(false);

	UE_LOG(LogTemp, Display, TEXT("TrafficBenchmarkMap %s: %s"), bSaved ? TEXT("guardado") : TEXT("ERROR al guardar"), *Filename);
	return bSaved ? 0 : 1;
#endif
}

