// Utilidades de editor para preparar assets de vehiculos de trafico (usadas por el pipeline
// Tools/VehiclePipeline desde Python). Solo hacen algo en el editor.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TrafficVehicleAssetLibrary.generated.h"

class USkeletalMesh;
class UPhysicsAsset;
class UMaterialInterface;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficVehicleAssetLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Fija el screen size de cada LOD (indice = LOD). Devuelve cuantos LODs se han cambiado. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static int32 SetSkeletalMeshLODScreenSizes(USkeletalMesh* Mesh, const TArray<float>& ScreenSizes);

	/** Lee los screen sizes actuales. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static TArray<float> GetSkeletalMeshLODScreenSizes(USkeletalMesh* Mesh);

	/** Deja en el physics asset solo los cuerpos de los huesos indicados (y borra las constraints que
	 *  dependan de los eliminados). En vehiculos Chaos: solo Root; las ruedas van por raycast. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static int32 KeepOnlyPhysicsBodies(UPhysicsAsset* PhysicsAsset, const TArray<FName>& BonesToKeep);

	/** Asigna un material a un slot del skeletal mesh por nombre de slot. Devuelve false si no existe el slot. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static bool SetSkeletalMeshSlotMaterial(USkeletalMesh* Mesh, FName SlotName, UMaterialInterface* Material);

	/** Nombres de hueso de los cuerpos del physics asset. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static TArray<FName> GetPhysicsBodyBones(UPhysicsAsset* PhysicsAsset);

	/** Deja el cuerpo del hueso con UNA sola caja (sin esferas, capsulas ni convexos). Center y Size en cm,
	 *  en el espacio del hueso (Size = medidas completas). Para el chasis de un vehiculo Chaos: la caja no debe
	 *  llegar al suelo o las ruedas no cargan. Devuelve false si no hay cuerpo para ese hueso. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static bool SetPhysicsBodySingleBox(UPhysicsAsset* PhysicsAsset, FName BoneName, FVector Center, FVector Size);

	/** Caja (min, max) de las formas del cuerpo del hueso, en el espacio del hueso. Para comprobar. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Editor")
	static FBox GetPhysicsBodyBounds(UPhysicsAsset* PhysicsAsset, FName BoneName);
};
