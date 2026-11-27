#include "BlueprintLibraries/TrafficVehicleAssetLibrary.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/SkinnedAssetCommon.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/PhysicsConstraintTemplate.h"
#include "Materials/MaterialInterface.h"

int32 UTrafficVehicleAssetLibrary::SetSkeletalMeshLODScreenSizes(USkeletalMesh* Mesh, const TArray<float>& ScreenSizes)
{
	int32 Changed = 0;
#if WITH_EDITOR
	if (!Mesh)
	{
		return 0;
	}
	Mesh->Modify();
	for (int32 i = 0; i < ScreenSizes.Num() && i < Mesh->GetLODNum(); ++i)
	{
		if (FSkeletalMeshLODInfo* Info = Mesh->GetLODInfo(i))
		{
			Info->ScreenSize = FPerPlatformFloat(ScreenSizes[i]);
			++Changed;
		}
	}
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
#endif
	return Changed;
}

TArray<float> UTrafficVehicleAssetLibrary::GetSkeletalMeshLODScreenSizes(USkeletalMesh* Mesh)
{
	TArray<float> Out;
	if (Mesh)
	{
		for (int32 i = 0; i < Mesh->GetLODNum(); ++i)
		{
			if (const FSkeletalMeshLODInfo* Info = Mesh->GetLODInfo(i))
			{
				Out.Add(Info->ScreenSize.Default);
			}
		}
	}
	return Out;
}

int32 UTrafficVehicleAssetLibrary::KeepOnlyPhysicsBodies(UPhysicsAsset* PhysicsAsset, const TArray<FName>& BonesToKeep)
{
	int32 Removed = 0;
#if WITH_EDITOR
	if (!PhysicsAsset)
	{
		return 0;
	}
	PhysicsAsset->Modify();
	TSet<FName> Kept;
	for (int32 i = PhysicsAsset->SkeletalBodySetups.Num() - 1; i >= 0; --i)
	{
		USkeletalBodySetup* Body = PhysicsAsset->SkeletalBodySetups[i];
		if (!Body || !BonesToKeep.Contains(Body->BoneName))
		{
			PhysicsAsset->SkeletalBodySetups.RemoveAt(i);
			++Removed;
		}
		else
		{
			Kept.Add(Body->BoneName);
		}
	}
	for (int32 i = PhysicsAsset->ConstraintSetup.Num() - 1; i >= 0; --i)
	{
		const UPhysicsConstraintTemplate* C = PhysicsAsset->ConstraintSetup[i];
		if (!C || !Kept.Contains(C->DefaultInstance.ConstraintBone1) || !Kept.Contains(C->DefaultInstance.ConstraintBone2))
		{
			PhysicsAsset->ConstraintSetup.RemoveAt(i);
		}
	}
	PhysicsAsset->UpdateBodySetupIndexMap();
	PhysicsAsset->UpdateBoundsBodiesArray();
	PhysicsAsset->PostEditChange();
	PhysicsAsset->MarkPackageDirty();
#endif
	return Removed;
}

TArray<FName> UTrafficVehicleAssetLibrary::GetPhysicsBodyBones(UPhysicsAsset* PhysicsAsset)
{
	TArray<FName> Out;
	if (PhysicsAsset)
	{
		for (const USkeletalBodySetup* Body : PhysicsAsset->SkeletalBodySetups)
		{
			if (Body) Out.Add(Body->BoneName);
		}
	}
	return Out;
}

static USkeletalBodySetup* FindBodyForBone(UPhysicsAsset* PhysicsAsset, FName BoneName)
{
	if (!PhysicsAsset)
	{
		return nullptr;
	}
	for (USkeletalBodySetup* Body : PhysicsAsset->SkeletalBodySetups)
	{
		if (Body && Body->BoneName == BoneName)
		{
			return Body;
		}
	}
	return nullptr;
}

bool UTrafficVehicleAssetLibrary::SetPhysicsBodySingleBox(UPhysicsAsset* PhysicsAsset, FName BoneName, FVector Center, FVector Size)
{
#if WITH_EDITOR
	USkeletalBodySetup* Body = FindBodyForBone(PhysicsAsset, BoneName);
	if (!Body)
	{
		return false;
	}
	PhysicsAsset->Modify();
	Body->Modify();
	Body->AggGeom.EmptyElements();
	FKBoxElem Box(Size.X, Size.Y, Size.Z);
	Box.Center = Center;
	Box.Rotation = FRotator::ZeroRotator;
	Body->AggGeom.BoxElems.Add(Box);
	Body->InvalidatePhysicsData();
	Body->CreatePhysicsMeshes();
	Body->PostEditChange();
	PhysicsAsset->UpdateBoundsBodiesArray();
	PhysicsAsset->PostEditChange();
	PhysicsAsset->MarkPackageDirty();
	return true;
#else
	return false;
#endif
}

FBox UTrafficVehicleAssetLibrary::GetPhysicsBodyBounds(UPhysicsAsset* PhysicsAsset, FName BoneName)
{
	FBox Out(ForceInit);
	if (const USkeletalBodySetup* Body = FindBodyForBone(PhysicsAsset, BoneName))
	{
		Out = Body->AggGeom.CalcAABB(FTransform::Identity);
	}
	return Out;
}

bool UTrafficVehicleAssetLibrary::SetSkeletalMeshSlotMaterial(USkeletalMesh* Mesh, FName SlotName, UMaterialInterface* Material)
{
#if WITH_EDITOR
	if (!Mesh)
	{
		return false;
	}
	TArray<FSkeletalMaterial> Materials = Mesh->GetMaterials();
	for (FSkeletalMaterial& M : Materials)
	{
		if (M.MaterialSlotName == SlotName)
		{
			Mesh->Modify();
			M.MaterialInterface = Material;
			Mesh->SetMaterials(Materials);
			Mesh->PostEditChange();
			Mesh->MarkPackageDirty();
			return true;
		}
	}
#endif
	return false;
}
