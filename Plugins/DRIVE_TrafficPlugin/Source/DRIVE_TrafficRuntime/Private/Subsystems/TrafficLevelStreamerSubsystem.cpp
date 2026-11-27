#include "Subsystems/TrafficLevelStreamerSubsystem.h"
#include "Engine/LevelStreamingDynamic.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/MeshComponent.h"
#include "Materials/MaterialInstance.h"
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
	// Antes del BeginPlay de los actores: quita los que toman la camara o la entrada (p.ej. la demo de avance de obra).
	FString Quitar;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficQuitarActores="), Quitar, false) && !Quitar.IsEmpty())
	{
		RemoveActorsByClass(InWorld, Quitar);
	}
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

void UTrafficLevelStreamerSubsystem::RemoveActorsByClass(UWorld& InWorld, const FString& ClassList)
{
	TArray<FString> Names;
	ClassList.ParseIntoArray(Names, TEXT(","), true);
	TArray<AActor*> ToRemove;
	for (TActorIterator<AActor> It(&InWorld); It; ++It)
	{
		for (const UClass* C = It->GetClass(); C; C = C->GetSuperClass())
		{
			if (Names.Contains(C->GetName()))
			{
				ToRemove.Add(*It);
				break;
			}
		}
	}
	// Materiales con los que estos actores pintan encima de otras mallas (overlay): se limpian tambien, porque pueden
	// haber quedado puestos desde el editor.
	TSet<const UMaterialInterface*> Overlays;
	for (AActor* A : ToRemove)
	{
		for (TFieldIterator<FObjectPropertyBase> P(A->GetClass()); P; ++P)
		{
			if (P->PropertyClass && P->PropertyClass->IsChildOf(UMaterialInterface::StaticClass()))
			{
				if (const UMaterialInterface* M = Cast<UMaterialInterface>(P->GetObjectPropertyValue_InContainer(A)))
				{
					Overlays.Add(M);
				}
			}
		}
		UE_LOG(LogTrafficLevelStreamer, Display, TEXT("Quitado %s (%s) antes de empezar"), *A->GetActorNameOrLabel(), *A->GetClass()->GetName());
		A->Destroy();
	}
	if (ToRemove.IsEmpty())
	{
		UE_LOG(LogTrafficLevelStreamer, Display, TEXT("TrafficQuitarActores: ningun actor de %s en el mapa"), *ClassList);
	}
	if (Overlays.IsEmpty())
	{
		return;
	}
	auto FromRemoved = [&Overlays](const UMaterialInterface* M)
	{
		for (int32 Depth = 0; M && Depth < 8; ++Depth)
		{
			if (Overlays.Contains(M))
			{
				return true;
			}
			const UMaterialInstance* MI = Cast<UMaterialInstance>(M);
			M = MI ? MI->Parent.Get() : nullptr;
		}
		return false;
	};
	int32 Cleared = 0;
	for (TActorIterator<AActor> It(&InWorld); It; ++It)
	{
		TInlineComponentArray<UMeshComponent*> Meshes(*It);
		for (UMeshComponent* Mesh : Meshes)
		{
			if (FromRemoved(Mesh->GetOverlayMaterial()))
			{
				Mesh->SetOverlayMaterial(nullptr);
				++Cleared;
			}
		}
	}
	UE_LOG(LogTrafficLevelStreamer, Display, TEXT("Overlay limpiado en %d mallas"), Cleared);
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
