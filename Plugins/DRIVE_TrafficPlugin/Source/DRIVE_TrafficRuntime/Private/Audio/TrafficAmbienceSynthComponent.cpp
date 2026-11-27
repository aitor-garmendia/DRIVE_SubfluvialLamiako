#include "Audio/TrafficAmbienceSynthComponent.h"
#include "Sound/SoundAttenuation.h"

UTrafficAmbienceSynthComponent::UTrafficAmbienceSynthComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bAutoActivate = false;
	bAllowSpatialization = true;
	bOverrideAttenuation = true;
	PrimaryComponentTick.bCanEverTick = false;

	// Solo direccion: el nivel por distancia lo calcula el gestor sumando los coches del cuadrante.
	FSoundAttenuationSettings& A = AttenuationOverrides;
	A.bAttenuate = false;
	A.bSpatialize = true;
	A.bAttenuateWithLPF = false;
}

void UTrafficAmbienceSynthComponent::SetAmbienceInput(float Gain, float CutoffHz)
{
	InGain.store(Gain, std::memory_order_relaxed);
	InCutoff.store(CutoffHz, std::memory_order_relaxed);
}

bool UTrafficAmbienceSynthComponent::Init(int32& SampleRate)
{
	NumChannels = 1;
	Dsp.Init((float)SampleRate, Seed);
	return true;
}

int32 UTrafficAmbienceSynthComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	Dsp.Render(OutAudio, NumSamples, InGain.load(std::memory_order_relaxed), InCutoff.load(std::memory_order_relaxed));
	return NumSamples;
}
