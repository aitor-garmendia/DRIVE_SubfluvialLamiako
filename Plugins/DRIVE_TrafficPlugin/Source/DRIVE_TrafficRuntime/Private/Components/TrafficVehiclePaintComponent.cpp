#include "Components/TrafficVehiclePaintComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "GameFramework/Pawn.h"
#include "WheeledVehiclePawn.h"
#include "Components/TrafficVehicleLightsComponent.h"

UTrafficVehiclePaintComponent::UTrafficVehiclePaintComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UTrafficVehiclePaintComponent::BeginPlay()
{
	Super::BeginPlay();
	if (bRandomizeOnBeginPlay)
	{
		Randomize();
	}
}

void UTrafficVehiclePaintComponent::Randomize()
{
	float Total = 0.f;
	for (const FTrafficPaintVariant& V : Variants)
	{
		if (V.Material) Total += FMath::Max(V.Weight, 0.f);
	}
	if (Total <= 0.f)
	{
		return;
	}
	float Pick = FMath::FRand() * Total;
	for (int32 i = 0; i < Variants.Num(); ++i)
	{
		if (!Variants[i].Material) continue;
		Pick -= FMath::Max(Variants[i].Weight, 0.f);
		if (Pick <= 0.f)
		{
			ApplyVariant(i);
			return;
		}
	}
}

void UTrafficVehiclePaintComponent::ApplyVariant(int32 Index)
{
	if (!Variants.IsValidIndex(Index) || !Variants[Index].Material)
	{
		return;
	}
	// Coches con mallas marcadas "TrafficVisual" (carroceria Nanite estatica...): la pintura va al slot PaintSlotName de
	// todas las que lo tengan. Sin ninguna marcada, como antes: la malla esqueletica.
	bool bAnyTagged = false;
	if (AActor* Owner = GetOwner())
	{
		TArray<UMeshComponent*> Meshes;
		Owner->GetComponents<UMeshComponent>(Meshes);
		for (UMeshComponent* M : Meshes)
		{
			if (M && M->ComponentHasTag(UTrafficVehicleLightsComponent::VisualTag))
			{
				bAnyTagged = true;
				if (M->GetMaterialIndex(PaintSlotName) != INDEX_NONE)
				{
					M->SetMaterialByName(PaintSlotName, Variants[Index].Material);
				}
			}
		}
	}
	if (bAnyTagged)
	{
		return;
	}
	USkeletalMeshComponent* Mesh = nullptr;
	if (const AWheeledVehiclePawn* Vehicle = Cast<AWheeledVehiclePawn>(GetOwner()))
	{
		Mesh = Vehicle->GetMesh();
	}
	if (!Mesh && GetOwner())
	{
		Mesh = GetOwner()->FindComponentByClass<USkeletalMeshComponent>();
	}
	if (Mesh)
	{
		Mesh->SetMaterialByName(PaintSlotName, Variants[Index].Material);
	}
}
