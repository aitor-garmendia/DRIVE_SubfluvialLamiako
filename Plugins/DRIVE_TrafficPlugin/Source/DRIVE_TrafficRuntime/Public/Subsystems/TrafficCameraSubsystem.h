// Camara libre como la del visor IFC (DRIVE View): rueda = acercarse al cursor, boton derecho = orbitar, rueda pulsada = desplazar,
// WASD + Q/E = volar a una velocidad que depende de lo lejos que este lo que se mira.
// Solo cuando el jugador lleva la camara libre (DefaultPawn); conduciendo o a pie no hace nada. Consola: drive.Camara 0/1.
#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficCameraSubsystem.generated.h"

class APawn;
class APlayerController;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficCameraSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Esta encendida (drive.Camara). */
	static bool IsEnabled();
	/** Esta manejando la camara de este mundo ahora mismo. */
	bool IsActive() const { return bActive; }

private:
	void Start(APlayerController& PC);
	void Stop();
	/** Lo que se ve bajo el cursor (o en el centro): ignora las piezas invisibles que tienen colision. */
	bool TraceVisible(const FVector& Origin, const FVector& Direction, FVector& OutPoint) const;
	bool CursorRay(const APlayerController& PC, FVector& Origin, FVector& Direction) const;
	void BeginDrag(APlayerController& PC, bool bOrbit);
	void UpdateDrag(APlayerController& PC);
	void Zoom(APlayerController& PC, float Direction);
	void UpdateFly(APlayerController& PC, float DeltaTime);

	TWeakObjectPtr<APlayerController> Controller;
	TWeakObjectPtr<APawn> Pawn;
	bool bActive = false;
	bool bOldCursor = false;
	bool bOldCollision = true;
	bool bOrbiting = false;
	bool bPanning = false;
	FVector2D LastMouse = FVector2D::ZeroVector;
	FVector Pivot = FVector::ZeroVector;
	float PivotDistance = 3000.f;
	float SpeedTimer = 0.f;
	float FlySpeed = 2000.f;
};
