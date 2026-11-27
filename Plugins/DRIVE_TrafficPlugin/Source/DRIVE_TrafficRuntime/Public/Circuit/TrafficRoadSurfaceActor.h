#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficRoadSurfaceActor.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;

/** Franja entre dos polilineas con el mismo numero de puntos (asfalto, marca vial, bordillo...). */
USTRUCT(BlueprintType)
struct FTrafficRoadStrip
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Road")
	TArray<FVector> Left;

	UPROPERTY(EditAnywhere, Category = "Road")
	TArray<FVector> Right;

	/** Indice en Materials. */
	UPROPERTY(EditAnywhere, Category = "Road")
	int32 Material = 0;
};

/** Poligono rellenado en abanico desde Center (isletas, mordientes de cruce, triangulos). */
USTRUCT(BlueprintType)
struct FTrafficRoadFan
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Road")
	FVector Center = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, Category = "Road")
	TArray<FVector> Ring;

	UPROPERTY(EditAnywhere, Category = "Road")
	bool bClosed = true;

	UPROPERTY(EditAnywhere, Category = "Road")
	int32 Material = 0;
};

/**
 * Geometria visual de la via (sin colision: los coches ruedan sobre el suelo del nivel).
 * Las piezas se guardan en coordenadas de mundo y la malla se regenera al construir el actor.
 */
UCLASS(meta = (DisplayName = "Traffic Road Surface"))
class DRIVE_TRAFFICRUNTIME_API ATrafficRoadSurfaceActor : public AActor
{
	GENERATED_BODY()

public:
	ATrafficRoadSurfaceActor();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Road")
	TArray<TObjectPtr<UMaterialInterface>> Materials;

	UPROPERTY(EditAnywhere, Category = "Road")
	TArray<FTrafficRoadStrip> Strips;

	UPROPERTY(EditAnywhere, Category = "Road")
	TArray<FTrafficRoadFan> Fans;

	/** Colision en el asfalto (material 0) y el cesped (material 3) para que los coches rueden sobre la calzada
	 *  (rampas, pasos a distinto nivel). Sin ella los coches ruedan sobre el suelo plano del nivel. */
	UPROPERTY(EditAnywhere, Category = "Road")
	bool bDrivableCollision = false;

	/** Escala de las UV de mundo (cm por repeticion). */
	UPROPERTY(EditAnywhere, Category = "Road")
	float UVTileCm = 400.f;

	UFUNCTION(CallInEditor, Category = "Road")
	void Rebuild();

	virtual void OnConstruction(const FTransform& Transform) override;

protected:
	virtual void BeginPlay() override;

private:
	UPROPERTY(VisibleAnywhere, Category = "Road")
	TObjectPtr<UProceduralMeshComponent> Mesh;
};
