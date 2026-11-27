// Zona de tunel: una caja colocada sobre el tunel.
//
// Al empezar la partida marca, una sola vez, los tramos de los carriles que la atraviesan (ASplineRoad::TunnelRangesS).
// Despues nadie hace colisiones ni overlaps: las luces de los coches (faros obligatorios en tuneles) comparan la S del
// coche con esos tramos, y el audio (reverberacion de tunel) mira si el oyente esta dentro de la caja.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficTunnelZone.generated.h"

class UBoxComponent;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficTunnelZone : public AActor
{
	GENERATED_BODY()

public:
	ATrafficTunnelZone();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="Traffic|Tunnel")
	TObjectPtr<UBoxComponent> Box;

	/** Paso de muestreo de los carriles (cm) al marcar los tramos. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Tunnel", meta=(ClampMin="50"))
	float SampleStepCm = 200.f;

	/** Reverberacion de tunel en el audio del trafico cuando el oyente esta dentro. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Tunnel")
	bool bReverb = true;

	/** El punto esta dentro de la caja (con su giro y escala). */
	bool ContainsPoint(const FVector& P) const;

	/** Marca los tramos de tunel en los carriles del mundo. Se llama en BeginPlay; publica para zonas creadas en juego. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Tunnel")
	int32 MarkLanes();

	/** El punto esta dentro de alguna zona de tunel de ese mundo (solo las que tienen reverberacion si bOnlyReverb). */
	static bool IsPointInAnyTunnel(const UWorld* World, const FVector& P, bool bOnlyReverb = false);

protected:
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type Reason) override;
};
