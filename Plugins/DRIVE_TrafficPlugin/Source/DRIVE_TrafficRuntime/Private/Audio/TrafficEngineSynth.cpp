#include "Audio/TrafficEngineSynth.h"
#include "Misc/FileHelper.h"

namespace
{
	constexpr int32 ControlBlock = 32;          // los filtros que dependen de rpm/carga se recalculan cada 32 muestras
}

// ---------------------------------------------------------------------------------------------------------------
// Filtros (RBJ, forma directa II transpuesta)

void FTrafficBiquad::SetLowpass(float Fs, float Fc, float Q)
{
	const float W = 2.f * PI * FMath::Clamp(Fc, 10.f, Fs * 0.45f) / Fs;
	const float C = FMath::Cos(W), Alpha = FMath::Sin(W) / (2.f * Q);
	const float A0 = 1.f + Alpha;
	B0 = (1.f - C) * 0.5f / A0; B1 = (1.f - C) / A0; B2 = B0;
	A1 = -2.f * C / A0; A2 = (1.f - Alpha) / A0;
}

void FTrafficBiquad::SetHighpass(float Fs, float Fc, float Q)
{
	const float W = 2.f * PI * FMath::Clamp(Fc, 10.f, Fs * 0.45f) / Fs;
	const float C = FMath::Cos(W), Alpha = FMath::Sin(W) / (2.f * Q);
	const float A0 = 1.f + Alpha;
	B0 = (1.f + C) * 0.5f / A0; B1 = -(1.f + C) / A0; B2 = B0;
	A1 = -2.f * C / A0; A2 = (1.f - Alpha) / A0;
}

void FTrafficBiquad::SetBandpass(float Fs, float Fc, float Q)
{
	const float W = 2.f * PI * FMath::Clamp(Fc, 10.f, Fs * 0.45f) / Fs;
	const float C = FMath::Cos(W), Alpha = FMath::Sin(W) / (2.f * Q);
	const float A0 = 1.f + Alpha;
	B0 = Alpha / A0; B1 = 0.f; B2 = -Alpha / A0;
	A1 = -2.f * C / A0; A2 = (1.f - Alpha) / A0;
}

// ---------------------------------------------------------------------------------------------------------------

float FTrafficEngineSynthDSP::Noise()
{
	// xorshift32 -> [-1, 1]
	Rng ^= Rng << 13;
	Rng ^= Rng >> 17;
	Rng ^= Rng << 5;
	return (float)(Rng & 0xFFFFFF) / (float)0x7FFFFF - 1.f;
}

void FTrafficEngineSynthDSP::Init(float InSampleRate, const FTrafficEngineVoiceConfig& InConfig)
{
	SampleRate = FMath::Max(8000.f, InSampleRate);
	Config = InConfig;
	Config.Cylinders = FMath::Clamp(Config.Cylinders, 1, 12);
	Config.IdleRpm = FMath::Max(300.f, Config.IdleRpm);
	Config.MaxRpm = FMath::Max(Config.IdleRpm + 1000.f, Config.MaxRpm);
	Rng = Config.Seed ? Config.Seed * 2654435761u : 1u;

	// Ordenes del ciclo de 4 tiempos (frecuencia base = rpm / 120). En un motor de encendido regular la energia esta
	// en los multiplos de la frecuencia de encendido (orden = n.o de cilindros); el desequilibrio entre cilindros pone
	// algo en los multiplos de la vuelta (orden 2). El V8 de ciguenal cruzado, con cada banco encendiendo a intervalos
	// irregulares, tiene mucho en los ordenes intermedios (4, 2): de ahi su borboteo.
	NumPartials = 0;
	const int32 Cyl = Config.bCrossPlaneV8 ? 8 : Config.Cylinders;
	for (int32 n = 1; n <= 192 && NumPartials < MaxPartials; ++n)
	{
		float W = 0.f;
		if (n % Cyl == 0)
		{
			W = 1.f;
		}
		else if (Config.bCrossPlaneV8)
		{
			W = (n % 4 == 0) ? 0.45f : ((n % 2 == 0) ? 0.2f : 0.08f);
		}
		else if (n % 2 == 0)
		{
			W = Config.bDiesel ? 0.25f : 0.16f;
		}
		if (W <= 0.f)
		{
			continue;
		}
		Order[NumPartials] = (float)n;
		Weight[NumPartials] = W;
		// Fase aleatoria: sin picos en el tiempo (con todas en fase la suma era un tren de golpes: el "petardeo").
		const float Ph = PI * (Noise() + 1.f);
		Re[NumPartials] = FMath::Cos(Ph);
		Im[NumPartials] = FMath::Sin(Ph);
		AmpCur[NumPartials] = 0.f;
		AmpStep[NumPartials] = 0.f;
		CosW[NumPartials] = 1.f;
		SinW[NumPartials] = 0.f;
		Drift[NumPartials] = 0.f;
		AmpJitter[NumPartials] = 0.f;
		++NumPartials;
	}
	ActivePartials = 0;

	FlowLP1 = FTrafficBiquad(); FlowLP2 = FTrafficBiquad();
	ClatterHP = FTrafficBiquad(); ClatterHP.SetHighpass(SampleRate, 1800.f, 0.7f);
	IntakeHP = FTrafficBiquad(); IntakeHP.SetHighpass(SampleRate, 1500.f, 0.7f);
	BodyBP = FTrafficBiquad(); BodyBP.SetBandpass(SampleRate, 520.f, 0.7f);
	TyreBP = FTrafficBiquad(); TyreBP.SetBandpass(SampleRate, 650.f, 0.6f);
	TyreBP2 = FTrafficBiquad(); TyreBP2.SetBandpass(SampleRate, 1700.f, 0.8f);
	WindLP = FTrafficBiquad(); WindLP.SetLowpass(SampleRate, 300.f, 0.7f);
	DcBlock = FTrafficBiquad(); DcBlock.SetHighpass(SampleRate, 25.f, 0.7f);
	ClatterPhase = 0.f;
	ElecPhase = 0.f;
	EngineOn = 1.f;
	Wobble = 0.f;
	bHasCur = false;
}

void FTrafficEngineSynthDSP::Render(float* Out, int32 NumSamples, const FTrafficEngineVoiceInput& Target)
{
	if (NumSamples <= 0)
	{
		return;
	}
	if (!bHasCur)
	{
		Cur = Target;
		bHasCur = true;
	}
	const FTrafficEngineVoiceInput From = Cur;
	const float InvN = 1.f / NumSamples;
	const float Fs = SampleRate;
	const float RpmRange = Config.MaxRpm;
	const int32 Cyl = Config.bCrossPlaneV8 ? 8 : Config.Cylinders;

	// Fundidos del modo electrico (~0,3 s).
	const float EngineOnRate = 1.f / (0.3f * Fs);

	// Silencioso segun el motor (frecuencia de corte base y apertura con rpm y carga).
	const float MuffBase = Config.bDiesel ? 90.f : (Config.bCrossPlaneV8 ? 100.f : 105.f);
	const float MuffSpan = Config.bDiesel ? 400.f : (Config.bCrossPlaneV8 ? 550.f : 480.f);

	float Rpm = From.Rpm, Load = From.Load, Speed = From.SpeedKmh, Gain = From.Gain, Pitch = From.Pitch;
	float FlowLevel = 0.f, ClatterLevel = 0.f, BodyLevel = 0.f, IntakeLevel = 0.f, TyreLevel = 0.f, WindLevel = 0.f;
	float ElecFreq = 0.f, ElecLevel = 0.f, EngineOnTarget = 1.f, FiringHz = 0.f;

	for (int32 i = 0; i < NumSamples; ++i)
	{
		if ((i % ControlBlock) == 0)
		{
			// Entrada interpolada en el bloque de control.
			const float T = FMath::Clamp((float)(i + ControlBlock * 0.5f) * InvN, 0.f, 1.f);
			Rpm = FMath::Clamp(FMath::Lerp(From.Rpm, Target.Rpm, T), Config.IdleRpm * 0.8f, Config.MaxRpm * 1.05f);
			Load = FMath::Clamp(FMath::Lerp(From.Load, Target.Load, T), 0.f, 1.f);
			Speed = FMath::Max(0.f, FMath::Lerp(From.SpeedKmh, Target.SpeedKmh, T));
			Gain = FMath::Clamp(FMath::Lerp(From.Gain, Target.Gain, T), 0.f, 1.f);
			Pitch = FMath::Clamp(FMath::Lerp(From.Pitch, Target.Pitch, T), 0.8f, 1.25f);

			// Fluctuacion lenta (paseo aleatorio, ~0,5 s): el timbre de un motor real nunca esta quieto.
			Wobble = FMath::Clamp(Wobble * 0.999f + 0.01f * Noise(), -1.f, 1.f);

			const float RpmN = FMath::Clamp(Rpm / RpmRange, 0.f, 1.f);
			const float CycleHz = Rpm * Pitch / 120.f;
			FiringHz = CycleHz * Cyl;

			// Ralenti: poco nivel y silencioso mas cerrado (zumbido grave). Corte de inyeccion en retencion.
			const float OffIdle = FMath::Clamp((Rpm - Config.IdleRpm * 1.1f) / (Config.IdleRpm * 0.6f), 0.f, 1.f);
			const float Revving = FMath::Max(OffIdle, Load);
			const float AboveIdle = FMath::Clamp((Rpm - Config.IdleRpm * 1.3f) / (Config.IdleRpm * 0.3f), 0.f, 1.f);
			const float FuelOn = FMath::Lerp(1.f, FMath::Clamp(Load / 0.08f, 0.f, 1.f), AboveIdle);
			const float CombustionScale = 0.15f + 0.85f * FuelOn;

			const float Fc = (MuffBase + MuffSpan * FMath::Pow(RpmN, 0.8f) * (0.6f + 0.4f * Load)) * (1.f + 0.08f * Wobble) * Pitch
				* FMath::Lerp(0.55f, 1.f, Revving);
			const float IdleQuiet = FMath::Lerp(0.22f, 1.f, Revving);
			const float EngineLevel = Config.Loudness * IdleQuiet * (0.65f + 0.35f * FMath::Pow(RpmN, 0.8f)) * (0.8f + 0.2f * Load);

			// Armonicos: envolvente del silencioso (24 dB/octava por encima de Fc), caida suave con la frecuencia y corte
			// por debajo de ~25 Hz. Se normaliza para que el conjunto tenga el nivel del motor sea cual sea el regimen.
			const float FMax = FMath::Min(3.5f * Fc, 3000.f);
			ActivePartials = 0;
			float SumSq = 0.f;
			float PartialTarget[MaxPartials];
			for (int32 k = 0; k < NumPartials; ++k)
			{
				const float F = Order[k] * CycleHz;
				if (F > FMax)
				{
					break;
				}
				const float R = F / Fc;
				const float Env = 1.f / (1.f + R * R * R * R);
				const float HighPass = (F * F) / (F * F + 25.f * 25.f);
				const float Slope = FMath::Pow(100.f / (F + 100.f), 0.3f);
				// Deriva lenta de tono e intensidad de cada armonico (motor vivo, no un tono de sintetizador).
				Drift[k] = Drift[k] * 0.995f + 0.0004f * Noise();
				AmpJitter[k] = FMath::Clamp(AmpJitter[k] * 0.995f + 0.01f * Noise(), -1.f, 1.f);
				const float A = Weight[k] * Env * HighPass * Slope * (1.f + 0.15f * AmpJitter[k]);
				PartialTarget[k] = A;
				SumSq += A * A;
				const float W = 2.f * PI * F * (1.f + Drift[k]) / Fs;
				CosW[k] = FMath::Cos(W);
				SinW[k] = FMath::Sin(W);
				// Renormaliza el fasor (el giro acumula error de redondeo).
				const float Mag = FMath::Sqrt(Re[k] * Re[k] + Im[k] * Im[k]);
				if (Mag > 1.0e-6f)
				{
					Re[k] /= Mag;
					Im[k] /= Mag;
				}
				ActivePartials = k + 1;
			}
			// Nivel eficaz de los armonicos = 0,02 x nivel del motor (el de la version de pulsos en crucero).
			const float Norm = SumSq > 1.0e-12f ? 0.02f * EngineLevel * CombustionScale / FMath::Sqrt(0.5f * SumSq) : 0.f;
			const int32 Steps = FMath::Min(ControlBlock, NumSamples - i);
			for (int32 k = 0; k < NumPartials; ++k)
			{
				const float Goal = k < ActivePartials ? PartialTarget[k] * Norm : 0.f;
				AmpStep[k] = (Goal - AmpCur[k]) / FMath::Max(1, Steps);
			}

			// Ruido de flujo del escape (aire, mas con carga): da el "soplo" que tiene un motor real.
			FlowLP1.SetLowpass(Fs, Fc * 1.2f, 0.7f);
			FlowLP2.SetLowpass(Fs, Fc * 2.f, 0.6f);
			FlowLevel = 0.012f * EngineLevel * (0.4f + 0.6f * Load) * (0.5f + 0.5f * FuelOn);
			// Traqueteo del diesel: textura continua modulada suavemente a la frecuencia de encendido (sin rafagas).
			ClatterLevel = Config.bDiesel ? 0.006f * EngineLevel * FuelOn * (0.6f + 0.4f * Load) : 0.f;
			BodyLevel = 0.004f * EngineLevel * (0.5f + 0.5f * Load);
			IntakeLevel = 0.003f * EngineLevel * (0.3f + 0.7f * Load) * RpmN;
			TyreBP.SetBandpass(Fs, 650.f * Pitch, 0.6f);
			TyreBP2.SetBandpass(Fs, 1700.f * Pitch, 0.8f);
			// Por encima de ~40 km/h el neumatico se oye tanto o mas que el motor.
			TyreLevel = 0.18f * FMath::Pow(Speed / 100.f, 1.3f);
			WindLevel = 0.06f * FMath::Pow(Speed / 120.f, 2.5f);

			EngineOnTarget = 1.f;
			if (Config.bHybridElectric && Speed < Config.HybridMaxKmh && Load < 0.6f)
			{
				EngineOnTarget = 0.f;
			}
			ElecFreq = (140.f + 17.f * Speed) * Pitch;
			// Zumbido electrico discreto (un tono puro alto sonaba artificial).
			ElecLevel = 0.008f * FMath::Clamp(Speed / 8.f, 0.f, 1.f) * (0.6f + 0.4f * Load);
		}

		// Armonicos del motor.
		float Harm = 0.f;
		for (int32 k = 0; k < NumPartials; ++k)
		{
			if (k >= ActivePartials && AmpCur[k] == 0.f && AmpStep[k] == 0.f)
			{
				break;
			}
			const float NewRe = Re[k] * CosW[k] - Im[k] * SinW[k];
			Im[k] = Re[k] * SinW[k] + Im[k] * CosW[k];
			Re[k] = NewRe;
			AmpCur[k] += AmpStep[k];
			if (AmpCur[k] < 0.f)
			{
				AmpCur[k] = 0.f;
			}
			Harm += AmpCur[k] * Im[k];
		}

		ClatterPhase += FiringHz / Fs;
		ClatterPhase -= FMath::FloorToFloat(ClatterPhase);
		const float Flow = FlowLP2.Process(FlowLP1.Process(Noise())) * FlowLevel * 8.f;
		const float Clatter = ClatterHP.Process(Noise()) * ClatterLevel * (0.7f + 0.3f * FMath::Sin(2.f * PI * ClatterPhase));
		const float Body = BodyBP.Process(Noise()) * BodyLevel;
		const float Intake = IntakeHP.Process(Noise()) * IntakeLevel;

		EngineOn += FMath::Clamp(EngineOnTarget - EngineOn, -EngineOnRate, EngineOnRate);
		const float Engine = (Harm + Flow + Clatter + Body + Intake) * EngineOn;

		float Elec = 0.f;
		if (Config.bHybridElectric)
		{
			ElecPhase += ElecFreq / Fs;
			ElecPhase -= FMath::FloorToFloat(ElecPhase);
			Elec = (FMath::Sin(2.f * PI * ElecPhase) + 0.3f * FMath::Sin(6.f * PI * ElecPhase)) * ElecLevel * (1.f - EngineOn);
		}

		const float Tyre = (TyreBP.Process(Noise()) + 0.5f * TyreBP2.Process(Noise())) * TyreLevel;
		const float Wind = WindLP.Process(Noise()) * WindLevel;
		float S = DcBlock.Process(Engine + Elec + Tyre + Wind) * Gain;
		// Limitador suave.
		S = S / (1.f + FMath::Abs(S));
		Out[i] = S;
	}
	Cur = Target;
}

bool FTrafficEngineSynthDSP::WriteWav16(const FString& Path, const TArray<float>& Samples, int32 SampleRate)
{
	TArray<uint8> Bytes;
	const int32 DataBytes = Samples.Num() * 2;
	auto U32 = [&](uint32 V) { Bytes.Append(reinterpret_cast<uint8*>(&V), 4); };
	auto U16 = [&](uint16 V) { Bytes.Append(reinterpret_cast<uint8*>(&V), 2); };
	Bytes.Append((const uint8*)"RIFF", 4); U32(36 + DataBytes); Bytes.Append((const uint8*)"WAVE", 4);
	Bytes.Append((const uint8*)"fmt ", 4); U32(16); U16(1); U16(1); U32(SampleRate); U32(SampleRate * 2); U16(2); U16(16);
	Bytes.Append((const uint8*)"data", 4); U32(DataBytes);
	for (float F : Samples)
	{
		U16((uint16)(int16)FMath::Clamp(FMath::RoundToInt(F * 32767.f), -32768, 32767));
	}
	return FFileHelper::SaveArrayToFile(Bytes, *Path);
}

// ---------------------------------------------------------------------------------------------------------------
// Murmullo del trafico lejano

float FTrafficAmbienceDSP::White()
{
	Rng ^= Rng << 13;
	Rng ^= Rng >> 17;
	Rng ^= Rng << 5;
	return (float)(Rng & 0xFFFFFF) / (float)0x7FFFFF - 1.f;
}

float FTrafficAmbienceDSP::Pink()
{
	// Ruido rosa (-3 dB/octava), aproximacion de P. Kellet.
	const float W = White();
	P0 = 0.99765f * P0 + W * 0.0990460f;
	P1 = 0.96300f * P1 + W * 0.2965164f;
	P2 = 0.57000f * P2 + W * 1.0526913f;
	return (P0 + P1 + P2 + W * 0.1848f) * 0.2f;
}

void FTrafficAmbienceDSP::Init(float InSampleRate, uint32 Seed)
{
	SampleRate = FMath::Max(8000.f, InSampleRate);
	Rng = Seed ? Seed * 2654435761u : 7u;
	P0 = P1 = P2 = 0.f;
	Lp1 = FTrafficBiquad(); Lp2 = FTrafficBiquad(); Rumble = FTrafficBiquad(); Hp = FTrafficBiquad();
	Rumble.SetLowpass(SampleRate, 120.f, 0.7f);
	Hp.SetHighpass(SampleRate, 30.f, 0.7f);
	Wobble = 0.f;

	// Calibracion: con ganancia 1 y sin perdida de agudos, el mismo nivel eficaz que una voz de motor en crucero.
	Norm = 1.f;
	CurGain = 1.f;
	CurCutoff = 2500.f;
	TArray<float> Tmp;
	Tmp.SetNumUninitialized(FMath::RoundToInt(SampleRate));
	Render(Tmp.GetData(), Tmp.Num(), 1.f, 2500.f);
	double Sum = 0.0;
	for (int32 i = Tmp.Num() / 4; i < Tmp.Num(); ++i)
	{
		Sum += Tmp[i] * Tmp[i];
	}
	const float Rms = FMath::Sqrt((float)(Sum / (Tmp.Num() * 3 / 4)));
	Norm = Rms > 1.0e-6f ? UnitRms / Rms : 1.f;
	CurGain = 0.f;
}

void FTrafficAmbienceDSP::Render(float* Out, int32 NumSamples, float TargetGain, float TargetCutoffHz)
{
	const float InvN = NumSamples > 0 ? 1.f / NumSamples : 0.f;
	const float G0 = CurGain, C0 = CurCutoff;
	float G = G0;
	for (int32 i = 0; i < NumSamples; ++i)
	{
		if ((i % 32) == 0)
		{
			const float T = FMath::Clamp((i + 16.f) * InvN, 0.f, 1.f);
			G = FMath::Lerp(G0, TargetGain, T);
			const float Fc = FMath::Clamp(FMath::Lerp(C0, TargetCutoffHz, T), 150.f, 6000.f);
			Lp1.SetLowpass(SampleRate, Fc, 0.7f);
			Lp2.SetLowpass(SampleRate, Fc * 1.5f, 0.6f);
		}
		const float N = Pink();
		// Sin ondulacion propia: el ruido modulado despacio sonaba a oleaje. El trafico lejano real es estable y grave.
		const float S = Hp.Process(Lp2.Process(Lp1.Process(N)) + 1.0f * Rumble.Process(N));
		Out[i] = S * Norm * G;
	}
	CurGain = TargetGain;
	CurCutoff = TargetCutoffHz;
}
