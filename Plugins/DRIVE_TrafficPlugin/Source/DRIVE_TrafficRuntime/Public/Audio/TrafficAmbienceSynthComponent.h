// Emisor del murmullo del trafico lejano (FTrafficAmbienceDSP). Se coloca hacia donde esta el trafico de su
// cuadrante; la distancia ya va en la ganancia (UTrafficAudioSubsystem), aqui solo se espacializa la direccion.

#pragma once

#include "CoreMinimal.h"
#include "Components/SynthComponent.h"
#include "Audio/TrafficEngineSynth.h"
#include <atomic>
#include "TrafficAmbienceSynthComponent.generated.h"

UCLASS(ClassGroup=(Traffic))
class DRIVE_TRAFFICRUNTIME_API UTrafficAmbienceSynthComponent : public USynthComponent
{
	GENERATED_BODY()

public:
	UTrafficAmbienceSynthComponent(const FObjectInitializer& ObjectInitializer);

	/** Gain 1 = un coche en crucero a 5 m. CutoffHz: perdida de agudos por la distancia. */
	void SetAmbienceInput(float Gain, float CutoffHz);

	uint32 Seed = 1;

protected:
	virtual bool Init(int32& SampleRate) override;
	virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override;

private:
	FTrafficAmbienceDSP Dsp;
	std::atomic<float> InGain { 0.f };
	std::atomic<float> InCutoff { 2500.f };
};
