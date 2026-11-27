#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Objects/TrafficCar.h"
#include "TrafficPoolManager.generated.h"

USTRUCT(BlueprintType)
struct FTrafficPoolConfig
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	TSubclassOf<ATrafficCar> CarClass = nullptr;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	int32 PrewarmCount = 10;
};

/** Bucket de coches disponibles por clase.
 *  Se encapsula en USTRUCT + UPROPERTY para que el GC mantenga referencias válidas.
 */
USTRUCT()
struct FTrafficPoolBucket
{
	GENERATED_BODY()

	UPROPERTY()
	TArray<TObjectPtr<ATrafficCar>> Cars;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficPoolManager : public AActor
{
	GENERATED_BODY()

public:
	ATrafficPoolManager();

protected:
	virtual void BeginPlay() override;

public:
	/** Configuración del pool por tipo de coche */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	TArray<FTrafficPoolConfig> PoolConfigs;

	/** Si true, crea automáticamente el pool en BeginPlay */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	bool bBuildPoolOnBeginPlay = true;

	/** Si true, escribe logs de depuración del pool */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Pool")
	bool bLogPoolEvents = false;

	/** Crea todas las instancias prewarm configuradas */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void BuildPool();

	/** Devuelve un coche libre de la clase pedida, o nullptr si no hay */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	ATrafficCar* AcquireCarByClass(TSubclassOf<ATrafficCar> CarClass);

	/** Devuelve un coche libre de cualquier clase configurada, probando en orden aleatorio */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	ATrafficCar* AcquireAnyConfiguredCar();

	/** Marca un coche como activo después de haberlo activado desde una SpawnArea */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void RegisterActivatedCar(ATrafficCar* Car);

	/** Devuelve el coche al pool */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void ReturnCarToPool(ATrafficCar* Car);

	/** Activa directamente un coche libre de una clase en un transform del mundo */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	ATrafficCar* SpawnPooledCarByClass(TSubclassOf<ATrafficCar> CarClass, FTransform SpawnTransform);

	/** Activa directamente un coche libre de cualquier clase configurada en un transform del mundo */
	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	ATrafficCar* SpawnAnyConfiguredPooledCar(FTransform SpawnTransform);

	/** Número de coches libres de una clase concreta */
	UFUNCTION(BlueprintPure, Category="Traffic|Pool")
	int32 GetAvailableCountByClass(TSubclassOf<ATrafficCar> CarClass) const;

	/** Número total de coches activos */
	UFUNCTION(BlueprintPure, Category="Traffic|Pool")
	int32 GetActiveCount() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void GetActiveCars(TArray<ATrafficCar*>& OutActiveCars) const;

	/** Número total de coches libres en todas las clases */
	UFUNCTION(BlueprintPure, Category="Traffic|Pool")
	int32 GetTotalAvailableCount() const;

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	ATrafficCar* SpawnPooledCarFromAllowedClasses(const TArray<TSubclassOf<ATrafficCar>>& AllowedClasses, FTransform SpawnTransform);

	UFUNCTION(BlueprintCallable, Category="Traffic|Pool")
	void LogPoolStatus() const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Speed Profiles")
	ETrafficRoadSpeedProfile ActiveRoadSpeedProfile = ETrafficRoadSpeedProfile::City;

	UFUNCTION(BlueprintCallable, Category="Traffic|Speed Profiles")
	void SetActiveRoadSpeedProfile(ETrafficRoadSpeedProfile NewProfile);

private:
	/** Backend interno: coches disponibles por clase.
	 *  OJO: UPROPERTY para que el GC no invalide los coches libres del pool.
	 */
	UPROPERTY()
	TMap<TSubclassOf<ATrafficCar>, FTrafficPoolBucket> AvailableCarsByClass;

	/** Todas las instancias creadas por el pool */
	UPROPERTY()
	TArray<TObjectPtr<ATrafficCar>> AllPooledCars;

	/** Coches actualmente activos en simulación */
	UPROPERTY()
	TArray<TObjectPtr<ATrafficCar>> ActiveCars;

	ATrafficCar* AcquireFreeCarInternal(TSubclassOf<ATrafficCar> CarClass);

	void AddActiveCarInternal(ATrafficCar* Car);
	void RemoveActiveCarInternal(ATrafficCar* Car);

	bool IsPoolAlreadyBuilt() const;
};