// Perfil sonoro del motor de un coche del trafico (sintesis procedural, ver Audio/TrafficEngineSynth.h).

#pragma once

#include "CoreMinimal.h"
#include "TrafficEngineSound.generated.h"

UENUM(BlueprintType)
enum class ETrafficEngineSoundType : uint8
{
	/** Se deduce del motor de Chaos: MaxRPM <= 5200 diesel; par >= 400 Nm y MaxRPM >= 7500 V8; si no, gasolina 4 cilindros. */
	Auto,
	PetrolInline4,
	Diesel4,
	/** V8 de ciguenal cruzado: encendido irregular en cada banco (el "borboteo" de un RS4). */
	PetrolV8CrossPlane
};

USTRUCT(BlueprintType)
struct DRIVE_TRAFFICRUNTIME_API FTrafficEngineSoundProfile
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound")
	bool bEnabled = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound")
	ETrafficEngineSoundType EngineType = ETrafficEngineSoundType::Auto;

	/** Hibrido enchufable: por debajo de HybridElectricMaxKmh y con poca carga va en electrico (motor apagado,
	 *  solo un zumbido electrico y los neumaticos). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound")
	bool bHybridElectricAtLowSpeed = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound", meta=(ClampMin="0"))
	float HybridElectricMaxKmh = 50.f;

	/** Longitud del escape (cm): fija la resonancia grave. 0 = segun el tipo de motor (con +-10 % por coche). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound", meta=(ClampMin="0"))
	float ExhaustLengthCm = 0.f;

	/** Volumen relativo (dB). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Traffic|Sound", meta=(UIMin="-12", UIMax="12"))
	float LoudnessDb = 0.f;
};
