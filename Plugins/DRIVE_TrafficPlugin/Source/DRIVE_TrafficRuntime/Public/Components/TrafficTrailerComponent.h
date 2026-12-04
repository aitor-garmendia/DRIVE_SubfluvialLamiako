// Semirremolque de un camion de trafico (p. ej. Scania S730 + furgon de 13,6 m).
//
// Sin union fisica: el remolque es un cuerpo cinematico que sigue a la quinta rueda con la geometria real de un
// semirremolque (el eje trasero va siempre hacia el enganche: curva tractriz, recorta en las curvas). No tiembla, cuesta
// muy poco y vale igual con el camion con fisica que en modo cinematico. El efecto de la carga en la aceleracion va en la
// ficha del camion (par repartido entre la masa total), no aqui.
//
// Se anade al Blueprint del camion. Puntos de enganche: huesos FifthWheel (camion) y KingPin (remolque).

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TrafficTrailerComponent.generated.h"

class ATrafficCar;
class UBoxComponent;
class UPoseableMeshComponent;
class USkeletalMesh;
class UStaticMesh;
class UStaticMeshComponent;

UCLASS(ClassGroup=(Traffic), meta=(BlueprintSpawnableComponent))
class DRIVE_TRAFFICRUNTIME_API UTrafficTrailerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTrafficTrailerComponent();

	/** Carroceria (Nanite), mismo origen y ejes que WheelMesh: frente +X, suelo z = 0. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer")
	TObjectPtr<UStaticMesh> BodyMesh;

	/** Malla esqueletica de las ruedas, con los huesos de rueda y el de enganche. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer")
	TObjectPtr<USkeletalMesh> WheelMesh;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer")
	FName TruckHitchBone = TEXT("FifthWheel");

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer")
	FName TrailerHitchBone = TEXT("KingPin");

	/** Huesos de rueda: los que empiezan por este texto. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer")
	FString WheelBonePrefix = TEXT("Phys_Wheel");

	/** Angulo maximo entre camion y remolque (grados). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer", meta=(ClampMin="10", ClampMax="90"))
	float MaxArticulationDeg = 75.f;

	/** La caja de colision empieza a esta distancia (cm) por detras del enganche: por delante esta la cabina. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer", meta=(ClampMin="0"))
	float CollisionStartBehindHitchCm = 260.f;

	/** Altura libre (cm) bajo la caja de colision. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer", meta=(ClampMin="0"))
	float CollisionBottomCm = 60.f;

	/** Si el enganche salta mas que esto (cm) en un frame (reciclado del pool), el remolque se coloca recto detras. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Traffic|Trailer", meta=(ClampMin="50"))
	float TeleportDistanceCm = 500.f;

	/** Coloca el remolque recto detras del camion. */
	UFUNCTION(BlueprintCallable, Category="Traffic|Trailer")
	void AlignBehindTruck();

	/** Angulo actual entre camion y remolque (grados, con signo). */
	UFUNCTION(BlueprintPure, Category="Traffic|Trailer")
	float GetArticulationDeg() const { return ArticulationDeg; }

	/** Centro (a ras de suelo), direccion y medio largo del remolque, para que los demas coches lo vean. */
	bool GetTrailerFootprint(FVector& OutCenter, FVector& OutForward, float& OutHalfLengthCm) const;

	/** Remolques existentes ahora mismo en la partida (0 = ningun coste para el resto del trafico). */
	static int32 GetNumTrailers() { return NumTrailers; }

	virtual void InitializeComponent() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

private:
	bool ReadGeometry();
	void CreateParts();
	void UpdateRearExtra();
	FVector GetHitchWorld() const;
	bool TraceGround(const FVector& At, FVector& OutPoint, FVector& OutNormal) const;
	void ApplyPose(float DeltaTime, bool bSnap);
	void SpinWheels(float DeltaTime);

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY(Transient)
	TObjectPtr<UPoseableMeshComponent> Wheels;

	UPROPERTY(Transient)
	TObjectPtr<UBoxComponent> Box;

	TWeakObjectPtr<ATrafficCar> Car;

	struct FWheel
	{
		FName Bone;
		FQuat RefRotation = FQuat::Identity;
	};
	TArray<FWheel> WheelBones;

	// Geometria (cm, espacio de cada malla)
	FVector HitchOnTruck = FVector::ZeroVector;
	FVector HitchOnTrailer = FVector::ZeroVector;
	FVector AxleGround = FVector::ZeroVector;
	FBox BodyBox = FBox(ForceInit);
	float RearFromTruckCenterCm = 0.f;
	float WheelRadiusCm = 50.f;
	bool bReady = false;

	// Estado
	FVector AxlePoint = FVector::ZeroVector;   // punto del eje trasero (x, y); z = suelo
	FVector LastHitch = FVector::ZeroVector;
	FVector GroundPoint = FVector::ZeroVector;
	FVector GroundNormal = FVector::UpVector;
	FVector SmoothedNormal = FVector::UpVector;
	float SmoothedGroundZ = 0.f;
	float GroundTraceTimer = 0.f;
	float ArticulationDeg = 0.f;
	float WheelAngleDeg = 0.f;
	float RolledCm = 0.f;
	bool bHasPose = false;
	bool bCounted = false;

	static int32 NumTrailers;
};
