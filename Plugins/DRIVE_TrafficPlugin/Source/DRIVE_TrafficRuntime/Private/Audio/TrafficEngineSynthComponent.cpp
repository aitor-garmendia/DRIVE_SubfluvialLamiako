#include "Audio/TrafficEngineSynthComponent.h"
#include "Sound/SoundAttenuation.h"

UTrafficEngineSynthComponent::UTrafficEngineSynthComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	bAutoActivate = false;
	bAllowSpatialization = true;
	bOverrideAttenuation = true;
	PrimaryComponentTick.bCanEverTick = false;

	// Atenuacion fisica de un coche en la calle: entero hasta 5 m y luego -6 dB cada vez que se dobla la distancia
	// (1/r), hasta 80 m (-24 dB). Es la misma ley con la que UTrafficAudioSubsystem suma el murmullo del trafico
	// lejano, asi un coche que deja de tener voz no salta de nivel. (Con NaturalSound caia -60 dB a 80 m: hasta ~20 m
	// sonaba casi igual, pero los coches de 40-80 m desaparecian.)
	FSoundAttenuationSettings& A = AttenuationOverrides;
	A.bAttenuate = true;
	A.bSpatialize = true;
	A.DistanceAlgorithm = EAttenuationDistanceModel::Custom;
	A.AttenuationShape = EAttenuationShape::Sphere;
	A.AttenuationShapeExtents = FVector(500.f, 0.f, 0.f);
	A.FalloffDistance = 7500.f;
	{
		FRichCurve* Curve = A.CustomAttenuationCurve.GetRichCurve();
		Curve->Reset();
		static const float Distances[] = { 5.f, 7.5f, 10.f, 15.f, 20.f, 30.f, 40.f, 60.f, 80.f };
		for (float D : Distances)
		{
			Curve->AddKey((D - 5.f) / 75.f, 5.f / D);
		}
	}
	A.bAttenuateWithLPF = true;
	A.LPFRadiusMin = 1500.f;
	A.LPFRadiusMax = 8000.f;
	A.LPFFrequencyAtMin = 20000.f;
	A.LPFFrequencyAtMax = 2500.f;
}

void UTrafficEngineSynthComponent::SetVoiceConfig(const FTrafficEngineVoiceConfig& InConfig)
{
	PendingConfig = InConfig;
	SynthCommand([this, InConfig]()
	{
		Dsp.Init((float)Rate, InConfig);
	});
}

void UTrafficEngineSynthComponent::SetVoiceInput(float Rpm, float Load, float SpeedKmh, float Gain, float Pitch)
{
	InRpm.store(Rpm, std::memory_order_relaxed);
	InLoad.store(Load, std::memory_order_relaxed);
	InSpeed.store(SpeedKmh, std::memory_order_relaxed);
	InGain.store(Gain, std::memory_order_relaxed);
	InPitch.store(Pitch, std::memory_order_relaxed);
}

bool UTrafficEngineSynthComponent::Init(int32& SampleRate)
{
	NumChannels = 1;
	Rate = SampleRate;
	Dsp.Init((float)Rate, PendingConfig);
	return true;
}

int32 UTrafficEngineSynthComponent::OnGenerateAudio(float* OutAudio, int32 NumSamples)
{
	FTrafficEngineVoiceInput In;
	In.Rpm = InRpm.load(std::memory_order_relaxed);
	In.Load = InLoad.load(std::memory_order_relaxed);
	In.SpeedKmh = InSpeed.load(std::memory_order_relaxed);
	In.Gain = InGain.load(std::memory_order_relaxed);
	In.Pitch = InPitch.load(std::memory_order_relaxed);
	Dsp.Render(OutAudio, NumSamples, In);
	return NumSamples;
}
