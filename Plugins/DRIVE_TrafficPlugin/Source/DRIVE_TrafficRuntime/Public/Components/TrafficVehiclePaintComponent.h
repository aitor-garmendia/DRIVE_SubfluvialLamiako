// Color de carroceria aleatorio por coche entre una lista de variantes (p.ej. los colores de
// catalogo del modelo). Solo intercambia la instancia de material del slot de pintura: no crea
// materiales dinamicos, asi que no rompe el batching.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TrafficVehiclePaintComponent.generated.h"

class UMaterialInterface;

USTRUCT(BlueprintType)
struct FTrafficPaintVariant
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Paint")
	TObjectPtr<UMaterialInterface> Material = nullptr;

	/** Peso relativo (frecuencia en la calle). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Paint", meta=(ClampMin="0"))
	float Weight = 1.f;
};

UCLASS(ClassGroup=(Traffic), meta=(BlueprintSpawnableComponent))
class DRIVE_TRAFFICRUNTIME_API UTrafficVehiclePaintComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTrafficVehiclePaintComponent();

	/** Nombre del slot de material de la pintura en la malla del coche. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Paint")
	FName PaintSlotName = TEXT("M_Leon_carpaint");

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Paint")
	TArray<FTrafficPaintVariant> Variants;

	/** Elegir color al empezar (y al llamar a Randomize, p.ej. al reciclar del pool). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Paint")
	bool bRandomizeOnBeginPlay = true;

	UFUNCTION(BlueprintCallable, Category="Traffic|Paint")
	void Randomize();

	UFUNCTION(BlueprintCallable, Category="Traffic|Paint")
	void ApplyVariant(int32 Index);

protected:
	virtual void BeginPlay() override;
};
