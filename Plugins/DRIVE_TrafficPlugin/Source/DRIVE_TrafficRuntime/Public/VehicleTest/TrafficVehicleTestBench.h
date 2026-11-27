// Banco de pruebas de dinamica vehicular (Chaos Vehicles).
//
// Conduce un vehiculo SIN la IA de trafico sobre una explanada plana y ejecuta maniobras
// estandar para comparar el comportamiento de Chaos con el de un turismo real:
//   acel      0-100 km/h a fondo
//   frenada   100-0 km/h a fondo
//   radio     radio constante R = 40 m con velocidad creciente (ISO 4138): g lateral maxima,
//             gradiente de balanceo y de subviraje, elevacion de ruedas / vuelco
//   escalon   golpe de volante a 80 km/h (ISO 7401): tiempo de respuesta y sobreoscilacion
//   anzueloNN "fishhook" de la NHTSA a NN km/h: resistencia al vuelco
//   iso3888   doble cambio de carril aproximado (ISO 3888-1) a 80 km/h
//
// Las configuraciones se aplican EN CALIENTE sobre la instancia (no se toca ningun asset):
//   Asset        valores del Blueprint tal cual
//   Realista     mu del neumatico = VTMu (1,0 por defecto) y ABS + control de traccion
//   RealistaCdM  Realista + centro de masas a VTCoMHeight cm del suelo (55 por defecto)
//   Chasis*      igual que la config. sin el prefijo, pero sustituyendo EN MEMORIA el cuerpo fisico por
//                una caja de chasis que empieza VTClearance cm (20) por encima del suelo
//
// Lanzamiento (desde el nivel del circuito; el poblador lo crea en lugar del trafico):
//   -TrafficVehicleTest [-VTClasses=/Game/...BP_X.BP_X_C,...] [-VTConfigs=Asset,Realista]
//   [-VTTests=acel,frenada,...] [-VTMu=1.0] [-VTCoMHeight=55] [-VTQuit]
// Resultados: Saved/VehicleTest/<fecha>/resumen.csv (+ una serie temporal CSV por prueba).

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TrafficVehicleTestBench.generated.h"

class UCameraComponent;
class UStaticMeshComponent;
class UChaosWheeledVehicleMovementComponent;
class APawn;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API ATrafficVehicleTestBench : public AActor
{
	GENERATED_BODY()

public:
	ATrafficVehicleTestBench();

	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;

	/** Vehiculos a probar. Si esta vacio se usa el Seat Leon. */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	TArray<TSoftClassPtr<APawn>> VehicleClasses;

	UPROPERTY(EditAnywhere, Category="VehicleTest")
	TArray<FString> Configs;

	UPROPERTY(EditAnywhere, Category="VehicleTest")
	TArray<FString> Tests;

	/** Coeficiente de rozamiento neumatico-asfalto objetivo en las configuraciones "Realista". */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float TargetMu = 1.0f;

	/** Altura del centro de masas sobre el suelo en "RealistaCdM" (cm). */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float TargetCoMHeightCm = 55.f;

	/** Centro de la explanada (lejos del circuito). */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	FVector PadCenter = FVector(500000.f, 0.f, 0.f);

	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float PadSizeCm = 400000.f;

	/** Par de freno maximo por rueda en las configuraciones "Realista" (Nm). */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float RealFrontBrakeTorque = 3000.f;

	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float RealRearBrakeTorque = 1500.f;

	/** Configuraciones "Chasis*": caja de chasis que empieza esta altura por encima de la base de las ruedas (cm). */
	UPROPERTY(EditAnywhere, Category="VehicleTest")
	float ChassisClearanceCm = 20.f;

	UPROPERTY(EditAnywhere, Category="VehicleTest")
	bool bQuitWhenDone = false;

	UPROPERTY(VisibleAnywhere, Category="VehicleTest")
	TObjectPtr<UStaticMeshComponent> Pad;

	UPROPERTY(VisibleAnywhere, Category="VehicleTest")
	TObjectPtr<UCameraComponent> Camera;

private:
	struct FRun
	{
		TSoftClassPtr<APawn> Class;
		FString ClassName;
		FString Config;
		FString Test;
		float Param = 0.f;
	};

	struct FSample
	{
		float T, X, Y, VKmh, AxG, AyG, YawRateDps, Roll, Pitch, SteerIn, SteerL, SteerR, Thr, Brk, PathErr;
		int32 Gear;
		float Rpm;
		int32 ContactMask;
		int32 AbsMask;
	};

	struct FPath
	{
		TArray<FVector2D> P;
		bool bClosed = false;
		int32 LastIdx = 0;
	};

	enum class EPhase : uint8 { Idle, Settle, Run, Done };

	// ---- secuencia ----
	void BuildQueue();
	void StartNextRun();
	void FinishRun(const FString& Outcome);
	void FinishAll();

	// ---- vehiculo ----
	bool SpawnVehicle(const FVector2D& Pos2D, float YawDeg);
	void ActivateWithoutAI();
	void ApplyConfig();
	void ApplyChassisOverride();

	/** Ficha tecnica de prueba (-VTSpec=fichero): lineas "Clase.Clave=Valor" que sustituyen motor, caja, traccion,
	 *  masa, aerodinamica y perfil de fisica antes de las pruebas, sin tocar los Blueprints. Devuelve si aplico algo. */
	bool ApplySpecOverride(const FString& ClassName);
	TMap<FString, FString> SpecValues;
	float BrakeAxleTorque[2] = { 0.f, 0.f };
	float BrakeAxleSkid[2] = { 0.f, 0.f };
	float BrakeAxleN[2] = { 0.f, 0.f };
	void MeasureStatic();
	void SetInputs(float Throttle, float Brake, float Steer);

	// ---- conduccion ----
	float SteerForWheelAngleDeg(float WheelAngleDeg) const;
	float FollowPath(FPath& Path, float LookAheadCm, float* OutLatErrCm = nullptr);
	float SpeedControl(float TargetKmh, float& OutBrake);

	// ---- pruebas (devuelven true al terminar) ----
	bool TickAcel(float Dt);
	bool TickFrenada(float Dt);
	bool TickRadio(float Dt);
	bool TickEscalon(float Dt);
	bool TickAnzuelo(float Dt);
	bool TickIso3888(float Dt);

	void Record(float PathErrCm);
	void UpdateChaseCamera(float Dt);
	void Metric(const FString& Name, double Value, const FString& Unit);
	void WriteSeries();

	// estado
	TArray<FRun> Queue;
	int32 RunIndex = -1;
	EPhase Phase = EPhase::Idle;
	float PhaseTime = 0.f;
	float RunTime = 0.f;
	int32 Step = 0;
	float StepTime = 0.f;

	UPROPERTY(Transient)
	TObjectPtr<APawn> Vehicle;

	UPROPERTY(Transient)
	TObjectPtr<UChaosWheeledVehicleMovementComponent> Move;

	UPROPERTY(Transient)
	TObjectPtr<class UPhysicsAsset> ChassisPA;

	FString OutDir;
	FString SummaryCsv;
	TArray<FSample> Samples;
	FPath Path;
	FVector2D Start2D = FVector2D::ZeroVector;
	FVector2D SkidCenter = FVector2D::ZeroVector;
	float PadTopZ = 0.f;

	// datos estaticos del vehiculo actual
	float WheelbaseCm = 270.f;
	float TrackCm = 155.f;
	float WidthCm = 180.f;
	float FrontMaxSteerDeg = 35.f;
	float SurfaceFriction = 0.7f;
	TArray<bool> WheelIsLeft;
	bool bConfigApplied = false;

	// medidas en curso
	float PrevVCms = 0.f;
	FVector PrevVel = FVector::ZeroVector;
	float AxFiltG = 0.f;
	float AyFiltG = 0.f;
	float LastThr = 0.f, LastBrk = 0.f, LastSteer = 0.f;
	float LastPathErr = 0.f;
	FVector2D MarkPos = FVector2D::ZeroVector;
	float MarkTime = 0.f;
	float MarkYaw = 0.f;
	float Peak1 = 0.f, Peak2 = 0.f, Peak3 = 0.f;
	float Acc1 = 0.f;
	int32 Count1 = 0, Count2 = 0;
	bool bFlag1 = false, bFlag2 = false;
	float OffPathTime = 0.f;
	float MaxVSeenKmh = 0.f;
	float SpeedInt = 0.f;
	float AySlowG = 0.f;
	float SteerRatio = 1.f;          // angulo real / angulo previsto por MaxSteerAngle x SteeringCurve
	float PeakWheelAngle = 0.f;
	TArray<bool> WheelIsFront;
	float RigStartAngleDeg = 0.f;
	FQuat RigQuat0 = FQuat::Identity;
	TArray<FString> PendingMetrics;
};
