// El jugador dentro del trafico.
//
// - Vehiculo externo (p.ej. el de DRIVE_InteractionSystem, cualquier pawn con movimiento de vehiculo Chaos o con
//   UTrafficUserComponent): se detecta solo el que posee el PlayerController y se le crea un doble invisible
//   (ATrafficCar en modo PlayerProxy) que la IA percibe como un coche mas. No hay que tocar el vehiculo ni su BP.
// - Coche de pruebas (-TrafficPlayer=teclado): un coche de trafico conducido con WASD/flechas y espacio (freno de mano),
//   con camara de persecucion. Clase con -TrafficPlayerClass=<ruta de la clase>.
// - Jugador con guion (-TrafficPlayer=guion, en AutoviaES): crucero, frenazo hasta parar en el carril, arranque,
//   cambio de carril brusco y frenazo parcial, midiendo choques, hueco minimo y TTC de los coches de detras.
// - Camara libre (-TrafficPlayer=libre): vuela con WASD + raton, E/Q sube/baja, Mayus rapido; sin colision. Sale en
//   -TrafficPlayerLane/-TrafficPlayerS si se dan. Con el coche de pruebas, la tecla V alterna entre conducir y volar.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficPlayerSubsystem.generated.h"

class ATrafficCar;
class ASplineRoad;
class APawn;
class UPrimitiveComponent;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficPlayerSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Deinitialize() override;

	/** Coche del jugador para la IA (el de pruebas o el doble del vehiculo externo). */
	ATrafficCar* GetPlayerTrafficCar() const;

private:
	void SpawnTestCar();
	void PlaceFreeCamera();
	void ToggleFreeCamera();
	APawn* GetOrSpawnFreePawn(const FVector& Loc, const FRotator& Rot);
	void UpdateKeyboard(float DeltaTime);
	void UpdateScript(float DeltaTime);
	void UpdateProxy(APawn* Pawn);
	void UpdateDiagnostics(float DeltaTime);
	ASplineRoad* FindLaneByName(const FString& Part) const;
	ASplineRoad* FindParallelLane(const ATrafficCar* Car, float SideCm) const;
	float PursuitSteer(const ATrafficCar* Car, ASplineRoad* Lane) const;

	UFUNCTION()
	void OnPlayerHit(UPrimitiveComponent* HitComp, AActor* OtherActor, UPrimitiveComponent* OtherComp, FVector NormalImpulse, const FHitResult& Hit);

	UPROPERTY(Transient)
	TObjectPtr<ATrafficCar> PlayerCar;

	UPROPERTY(Transient)
	TObjectPtr<ATrafficCar> Proxy;

	/** Peon volador de la camara libre. */
	UPROPERTY(Transient)
	TObjectPtr<APawn> FreePawn;

	TWeakObjectPtr<APawn> ProxyTarget;
	FString Mode;
	bool bModeParsed = false;
	bool bSpawnTried = false;
	float RunTime = 0.f;
	float SteerSmoothed = 0.f;

	// Guion
	float ScriptT = 0.f;
	int32 ScriptPhase = 0;
	ASplineRoad* ScriptLane = nullptr;
	bool bScriptDone = false;

	// Diagnostico: el coche de la IA que viene detras en el mismo carril.
	float DiagTimer = 0.f;
	float MinGapBehindCm = 1e9f;
	float MinTtcBehindSec = 1e9f;
	int32 Hits = 0;
	TMap<TWeakObjectPtr<AActor>, float> LastHitTime;
};
