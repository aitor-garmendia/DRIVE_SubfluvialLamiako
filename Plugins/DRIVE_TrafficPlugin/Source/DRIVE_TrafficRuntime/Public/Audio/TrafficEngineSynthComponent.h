// Voz de motor del trafico: sintetizador procedural (FTrafficEngineSynthDSP) en un componente de audio espacializado.
// Las voces las reparte UTrafficAudioSubsystem entre los coches mas cercanos al oyente.

#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Audio/TrafficEngineSynth.h"
#include <atomic>
#include "TrafficEngineSynthComponent.generated.h"

UCLASS(ClassGroup=(Traffic))
class DRIVE_TRAFFICRUNTIME_API UTrafficEngineSynthComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UTrafficEngineSynthComponent(const FObjectInitializer& ObjectInitializer);

	/** Cambia de motor (otro coche): reinicia el sintetizador en el hilo de audio. */
	void SetVoiceConfig(const FTrafficEngineVoiceConfig& InConfig);

	/** Estado del coche (hilo de juego). Gain 0 = fundido a silencio. */
	void SetVoiceInput(float Rpm, float Load, float SpeedKmh, float Gain, float Pitch = 1.f);

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FTrafficEngineSynthDSP Dsp;
	FTrafficEngineVoiceConfig PendingConfig;
	int32 Rate = 48000;
	std::atomic<float> InRpm { 800.f };
	std::atomic<float> InLoad { 0.f };
	std::atomic<float> InSpeed { 0.f };
	std::atomic<float> InGain { 0.f };
	std::atomic<float> InPitch { 1.f };
};
