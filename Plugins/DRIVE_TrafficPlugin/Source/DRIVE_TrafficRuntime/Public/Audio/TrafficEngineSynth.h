// Sintetizador procedural de motor (sin UObjects: corre en el hilo de audio y en el commandlet de pruebas).
//
// Modelo aditivo: el motor se construye con lo que llega al oido a unos metros, no con explosiones sueltas: la serie
// de armonicos del ciclo del motor (frecuencia base rpm/120; manda la de encendido, rpm x cilindros / 120), con fases
// aleatorias (sin picos en el tiempo) y una deriva lenta de tono e intensidad en cada uno, filtrada por el
// silencioso, mas ruido de flujo del escape. (La primera version generaba un pulso por explosion; filtrado o no, el
// oido seguia oyendo un tren de golpes: el "petardeo" de motor sintetico.) El V8 de ciguenal cruzado lleva mas
// energia en los ordenes intermedios (su borboteo) y el diesel un traqueteo continuo. Encima: admision, neumaticos y
// viento segun la velocidad, y el zumbido electrico de un hibrido cuando va con el motor apagado.

#pragma once

#include "CoreMinimal.h"

/** Configuracion de un motor para el sintetizador. */
struct DRIVE_TRAFFICRUNTIME_API FTrafficEngineVoiceConfig
{
	int32 Cylinders = 4;
	bool bDiesel = false;
	bool bCrossPlaneV8 = false;
	bool bHybridElectric = false;
	float HybridMaxKmh = 50.f;
	float IdleRpm = 800.f;
	float MaxRpm = 6500.f;
	float ExhaustLengthM = 2.2f;
	float Loudness = 1.f;
	uint32 Seed = 1;
};

/** Estado del coche que se manda al sintetizador. */
struct FTrafficEngineVoiceInput
{
	float Rpm = 800.f;
	/** Carga del motor 0..1 (acelerador). */
	float Load = 0.f;
	float SpeedKmh = 0.f;
	/** 0 = silencio (fundido al soltar la voz), 1 = normal. */
	float Gain = 1.f;
	/** Efecto Doppler: factor de frecuencia (1 = quieto respecto al oyente; >1 se acerca). */
	float Pitch = 1.f;
};

/** Filtro biquad (RBJ, forma directa II transpuesta). */
struct DRIVE_TRAFFICRUNTIME_API FTrafficBiquad
{
	float B0 = 1.f, B1 = 0.f, B2 = 0.f, A1 = 0.f, A2 = 0.f, Z1 = 0.f, Z2 = 0.f;
	float Process(float X)
	{
		const float Y = B0 * X + Z1;
		Z1 = B1 * X - A1 * Y + Z2;
		Z2 = B2 * X - A2 * Y;
		return Y;
	}
	void SetLowpass(float Fs, float Fc, float Q);
	void SetHighpass(float Fs, float Fc, float Q);
	void SetBandpass(float Fs, float Fc, float Q);
};

class DRIVE_TRAFFICRUNTIME_API FTrafficEngineSynthDSP
{
public:
	void Init(float InSampleRate, const FTrafficEngineVoiceConfig& InConfig);

	/** Genera NumSamples muestras mono. La entrada se interpola desde la del bloque anterior (sin escalones). */
	void Render(float* Out, int32 NumSamples, const FTrafficEngineVoiceInput& Target);

	/** WAV mono de 16 bits (commandlet de pruebas). */
	static bool WriteWav16(const FString& Path, const TArray<float>& Samples, int32 SampleRate);

	static constexpr int32 MaxPartials = 64;

private:
	float Noise();

	float SampleRate = 48000.f;
	FTrafficEngineVoiceConfig Config;

	// Armonicos del ciclo del motor (orden n = n x rpm/120): oscilador de fasor (Re, Im) girando a su frecuencia, con
	// peso segun el orden (los de la frecuencia de encendido mandan; el resto da la irregularidad), fase inicial
	// aleatoria y deriva lenta de tono e intensidad propia.
	int32 NumPartials = 0;
	float Order[MaxPartials];
	float Weight[MaxPartials];
	float Re[MaxPartials];
	float Im[MaxPartials];
	float AmpCur[MaxPartials];
	float AmpStep[MaxPartials];
	float CosW[MaxPartials];
	float SinW[MaxPartials];
	float Drift[MaxPartials];
	float AmpJitter[MaxPartials];
	int32 ActivePartials = 0;

	FTrafficBiquad FlowLP1, FlowLP2;
	FTrafficBiquad ClatterHP;
	FTrafficBiquad IntakeHP;
	FTrafficBiquad BodyBP;
	FTrafficBiquad TyreBP;
	FTrafficBiquad TyreBP2;
	FTrafficBiquad WindLP;
	FTrafficBiquad DcBlock;
	float ClatterPhase = 0.f;
	float ElecPhase = 0.f;
	float EngineOn = 1.f;
	float Wobble = 0.f;
	uint32 Rng = 1;
	FTrafficEngineVoiceInput Cur;
	bool bHasCur = false;
};

/**
 * Murmullo del trafico lejano: ruido rosa (rodadura y motores mezclados) con un retumbo grave, que pierde agudos con
 * la distancia (absorcion del aire). Gain 1 = lo que suena un coche en crucero a 5 m (mismo nivel que una voz de motor).
 */
class DRIVE_TRAFFICRUNTIME_API FTrafficAmbienceDSP
{
public:
	void Init(float InSampleRate, uint32 Seed);
	void Render(float* Out, int32 NumSamples, float TargetGain, float TargetCutoffHz);

	/** Nivel eficaz de referencia (el de una voz de motor en crucero a 50 km/h, sin volumen del juego). */
	static constexpr float UnitRms = 0.022f;

private:
	float Pink();
	float White();
	float SampleRate = 48000.f;
	uint32 Rng = 1;
	float P0 = 0.f, P1 = 0.f, P2 = 0.f;
	FTrafficBiquad Lp1, Lp2, Rumble, Hp;
	float Norm = 1.f;
	float CurGain = 0.f, CurCutoff = 2500.f;
	float Wobble = 0.f;
};
