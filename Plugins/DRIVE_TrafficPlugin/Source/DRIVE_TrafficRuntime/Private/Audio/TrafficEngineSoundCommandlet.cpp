#include "Audio/TrafficEngineSoundCommandlet.h"
#include "Audio/TrafficEngineSynth.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "HAL/FileManager.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficEngineSound, Log, All);

namespace
{
	struct FDemoCar
	{
		const TCHAR* Name;
		FTrafficEngineVoiceConfig Cfg;
	};

	/** Recorrido de prueba parecido al trafico: devuelve rpm, carga y velocidad en el instante T (s). */
	FTrafficEngineVoiceInput Timeline(float T, const FTrafficEngineVoiceConfig& C)
	{
		FTrafficEngineVoiceInput In;
		const float Idle = C.IdleRpm, Max = C.MaxRpm;
		if (T < 2.f)
		{
			// Ralenti parado.
			In.Rpm = Idle; In.Load = 0.05f; In.SpeedKmh = 0.f;
		}
		else if (T < 10.f)
		{
			// Arrancada tranquila de ciudad: 3 marchas, cambia hacia el 38 % del corte (~2400 rpm en gasolina).
			const float Dur[3] = { 2.2f, 2.6f, 3.2f };
			float Tg = T - 2.f;
			int32 Gear = 0;
			while (Gear < 2 && Tg > Dur[Gear]) { Tg -= Dur[Gear]; ++Gear; }
			const float F = FMath::Clamp(Tg / Dur[Gear], 0.f, 1.f);
			const float Top = Max * 0.38f;
			const float From = Gear == 0 ? Idle * 1.3f : Top * 0.62f;
			In.Rpm = FMath::Lerp(From, Top, F);
			In.Load = 0.35f;
			In.SpeedKmh = 50.f * (T - 2.f) / 8.f;
		}
		else if (T < 13.f)
		{
			// Crucero a 50 km/h con poca carga.
			In.Rpm = Max * 0.3f; In.Load = 0.2f; In.SpeedKmh = 50.f;
		}
		else if (T < 17.f)
		{
			// A fondo (incorporacion): una marcha hasta el 85 % del corte.
			const float F = (T - 13.f) / 4.f;
			In.Rpm = FMath::Lerp(Max * 0.35f, Max * 0.85f, F);
			In.Load = 1.f;
			In.SpeedKmh = FMath::Lerp(50.f, 90.f, F);
		}
		else
		{
			// Levanta el pie: retencion.
			const float F = FMath::Clamp((T - 17.f) / 2.f, 0.f, 1.f);
			In.Rpm = FMath::Lerp(Max * 0.85f, Max * 0.45f, F);
			In.Load = 0.f;
			In.SpeedKmh = FMath::Lerp(90.f, 80.f, F);
		}
		In.Gain = 1.f;
		return In;
	}
}

int32 UTrafficEngineSoundCommandlet::Main(const FString& Params)
{
	const int32 Fs = 48000;
	const float Duration = 19.f;
	const FString Dir = FPaths::ProjectSavedDir() / TEXT("TrafficEngineSound");
	IFileManager::Get().MakeDirectory(*Dir, true);

	TArray<FDemoCar> Cars;
	auto Add = [&](const TCHAR* Name, int32 Cyl, bool bDiesel, bool bV8, bool bHybrid, float Idle, float Max, float ExhaustM, float Loud)
	{
		FDemoCar C;
		C.Name = Name;
		C.Cfg.Cylinders = Cyl; C.Cfg.bDiesel = bDiesel; C.Cfg.bCrossPlaneV8 = bV8; C.Cfg.bHybridElectric = bHybrid;
		C.Cfg.IdleRpm = Idle; C.Cfg.MaxRpm = Max; C.Cfg.ExhaustLengthM = ExhaustM; C.Cfg.Loudness = Loud;
		C.Cfg.Seed = Cars.Num() + 1;
		Cars.Add(C);
	};
	Add(TEXT("SeatLeon_gasolina"), 4, false, false, false, 800.f, 6500.f, 2.2f, 1.f);
	Add(TEXT("SeatLeon_hibrido"), 4, false, false, true, 800.f, 6500.f, 2.2f, 1.f);
	Add(TEXT("VWGolfGTI"), 4, false, false, false, 750.f, 6700.f, 2.0f, 1.f);
	Add(TEXT("AudiRS4_V8"), 8, false, true, false, 750.f, 8250.f, 2.0f, 1.f);
	Add(TEXT("VWCaddy_diesel"), 4, true, false, false, 800.f, 4800.f, 2.6f, 1.05f);
	Add(TEXT("NissanQashqai"), 4, false, false, false, 700.f, 6300.f, 2.3f, 1.f);

	const int32 Block = 512;
	for (const FDemoCar& C : Cars)
	{
		FTrafficEngineSynthDSP Dsp;
		Dsp.Init((float)Fs, C.Cfg);
		TArray<float> Samples;
		Samples.SetNumZeroed(FMath::RoundToInt(Duration * Fs));
		FString Csv = TEXT("t,rpm,carga,kmh\n");
		float Peak = 0.f;
		double SumSq = 0.0;
		for (int32 Pos = 0; Pos < Samples.Num(); Pos += Block)
		{
			const int32 N = FMath::Min(Block, Samples.Num() - Pos);
			const float T = (Pos + N) / (float)Fs;
			const FTrafficEngineVoiceInput In = Timeline(T, C.Cfg);
			Dsp.Render(Samples.GetData() + Pos, N, In);
			if ((Pos / Block) % 1 == 0)
			{
				Csv += FString::Printf(TEXT("%.4f,%.1f,%.3f,%.1f\n"), T, In.Rpm, In.Load, In.SpeedKmh);
			}
		}
		for (float S : Samples)
		{
			Peak = FMath::Max(Peak, FMath::Abs(S));
			SumSq += S * S;
		}
		const FString Wav = Dir / FString(C.Name) + TEXT(".wav");
		FTrafficEngineSynthDSP::WriteWav16(Wav, Samples, Fs);
		FFileHelper::SaveStringToFile(Csv, *(Dir / FString(C.Name) + TEXT(".csv")));
		UE_LOG(LogTrafficEngineSound, Display, TEXT("SONIDO %s -> %s | pico %.3f | RMS %.3f"), C.Name, *Wav, Peak,
			FMath::Sqrt(SumSq / FMath::Max(1, Samples.Num())));
	}

	// Murmullo lejano: 4 s con ganancia 1 y agudos completos (debe dar el RMS de referencia), luego 8 s alejandose
	// (agudos de 2500 a 300 Hz con ganancia 0,3).
	{
		FTrafficAmbienceDSP Amb;
		Amb.Init((float)Fs, 3u);
		TArray<float> Samples;
		Samples.SetNumZeroed(12 * Fs);
		double SumSq = 0.0;
		int32 NumRef = 0;
		for (int32 Pos = 0; Pos < Samples.Num(); Pos += Block)
		{
			const int32 N = FMath::Min(Block, Samples.Num() - Pos);
			const float T = (Pos + N) / (float)Fs;
			const float G = T < 4.f ? 1.f : 0.3f;
			const float Fc = T < 4.f ? 2500.f : FMath::Lerp(2500.f, 300.f, FMath::Clamp((T - 4.f) / 8.f, 0.f, 1.f));
			Amb.Render(Samples.GetData() + Pos, N, G, Fc);
			if (T > 1.f && T < 4.f)
			{
				for (int32 i = 0; i < N; ++i) { SumSq += Samples[Pos + i] * Samples[Pos + i]; }
				NumRef += N;
			}
		}
		const FString Wav = Dir / TEXT("murmullo.wav");
		FTrafficEngineSynthDSP::WriteWav16(Wav, Samples, Fs);
		UE_LOG(LogTrafficEngineSound, Display, TEXT("SONIDO murmullo -> %s | RMS con ganancia 1: %.4f (referencia %.4f)"), *Wav,
			FMath::Sqrt(SumSq / FMath::Max(1, NumRef)), FTrafficAmbienceDSP::UnitRms);
	}
	return 0;
}
