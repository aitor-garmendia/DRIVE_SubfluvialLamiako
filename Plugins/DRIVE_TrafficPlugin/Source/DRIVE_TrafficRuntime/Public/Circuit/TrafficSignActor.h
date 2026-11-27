#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficSignActor.generated.h"

class UProceduralMeshComponent;
class UMaterialInterface;

/** Una placa de senal (lamina del catalogo 8.1-IC del generador de senales). */
USTRUCT(BlueprintType)
struct FTrafficSignPlate
{
	GENERATED_BODY()

	/** Codigo de la senal (R-1, P-4...). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	FString Code;

	/** Contorno de la placa en mm, coordenadas de la lamina (x a la derecha, y hacia abajo). */
	UPROPERTY(EditAnywhere, Category = "Sign")
	TArray<FVector2D> OutlineMm;

	/** Tamano de la lamina en mm (su viewBox). */
	UPROPERTY(EditAnywhere, Category = "Sign")
	FVector2D LaminaMm = FVector2D(900.f, 900.f);

	/** Escala lamina -> placa real (tamano de la via / tamano dibujado). */
	UPROPERTY(EditAnywhere, Category = "Sign")
	float Scale = 1.f;

	/** Material de la cara (textura de la lamina). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	TObjectPtr<UMaterialInterface> FaceMaterial;
};

/**
 * Senal vertical en poste: placas apiladas (la primera arriba), dorso galvanizado con reborde
 * perimetral de 25 mm y poste de tubo 80 x 40. El actor mira (+X) hacia el trafico que la lee;
 * su origen es el pie del poste. Borde inferior de la placa mas baja a BottomHeightCm.
 */
UCLASS(meta = (DisplayName = "Traffic Sign (8.1-IC)"))
class DRIVE_TRAFFICRUNTIME_API ATrafficSignActor : public AActor
{
	GENERATED_BODY()

public:
	ATrafficSignActor();

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	TArray<FTrafficSignPlate> Plates;

	/** Altura del borde inferior de la placa mas baja sobre el pie del poste (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	float BottomHeightCm = 180.f;

	/** Separacion vertical entre placas (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	float PlateGapCm = 5.f;

	/** Seccion del poste (cm): ancho visto de frente x fondo. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	FVector2D PostSectionCm = FVector2D(8.f, 4.f);

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Sign")
	TObjectPtr<UMaterialInterface> GalvanizedMaterial;

	UFUNCTION(CallInEditor, Category = "Sign")
	void Rebuild();

	virtual void OnConstruction(const FTransform& Transform) override;

protected:
	virtual void BeginPlay() override;

private:
	UPROPERTY(VisibleAnywhere, Category = "Sign")
	TObjectPtr<UProceduralMeshComponent> Mesh;
};
