#include "Audio/TrafficAudioSubsystem.h"
#include "Audio/TrafficEngineSynthComponent.h"
#include "Audio/TrafficAmbienceSynthComponent.h"
#include "Objects/TrafficCar.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "GameFramework/PlayerController.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "AudioMixerBlueprintLibrary.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Objects/TrafficTunnelZone.h"
#include "Sound/ReverbEffect.h"
#include "Kismet/GameplayStatics.h"

static TAutoConsoleVariable<int32> CVarTrafficAudioEnable(
	TEXT("traffic.Audio.Enable"), 1,
	TEXT("Sonido de motor de los coches del trafico (sintesis procedural). 0 = apagado."), ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficAudioVoices(
	TEXT("traffic.Audio.Voices"), 12,
	TEXT("Numero de coches que suenan a la vez (los mas cercanos al oyente)."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficAudioMaxDistance(
	TEXT("traffic.Audio.MaxDistance"), 8000.f,
	TEXT("Distancia maxima (cm) a la que un coche puede tener voz."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficAudioVolume(
	TEXT("traffic.Audio.Volume"), 0.8f,
	TEXT("Volumen del sonido del trafico (motores y murmullo; multiplicador). Discreto por defecto: es ambiente, no protagonista."), ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficAudioAmbience(
	TEXT("traffic.Audio.Ambience"), 1,
	TEXT("Murmullo del trafico lejano (coches sin voz propia hasta traffic.Audio.AmbienceMaxDistance). 0 = apagado."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficAudioAmbienceVolume(
	TEXT("traffic.Audio.AmbienceVolume"), 0.8f,
	TEXT("Volumen del murmullo respecto a las voces (1 = coherente con ellas: misma ley de distancia)."), ECVF_Default);

static TAutoConsoleVariable<float> CVarTrafficAudioAmbienceMaxDistance(
	TEXT("traffic.Audio.AmbienceMaxDistance"), 40000.f,
	TEXT("Distancia maxima (cm) de los coches que suman al murmullo."), ECVF_Default);

static TAutoConsoleVariable<int32> CVarTrafficAudioTunnelReverb(
	TEXT("traffic.Audio.TunnelReverb"), 1,
	TEXT("Reverberacion de tunel cuando el oyente esta dentro de una zona de tunel. 0 = apagada."), ECVF_Default);

void UTrafficAudioSubsystem::UpdateTunnelReverb(const FVector& ListenerLoc)
{
	UWorld* W = GetWorld();
	const bool bWant = CVarTrafficAudioTunnelReverb.GetValueOnGameThread() != 0 &&
		ATrafficTunnelZone::IsPointInAnyTunnel(W, ListenerLoc, true);
	if (bWant == bTunnelReverbOn)
	{
		return;
	}
	bTunnelReverbOn = bWant;
	if (bWant)
	{
		if (!TunnelReverb)
		{
			// Tunel de hormigon: reflexiones tempranas fuertes y cercanas, cola larga (~2,6 s) con los agudos apagados.
			TunnelReverb = NewObject<UReverbEffect>(this);
			TunnelReverb->Density = 1.f;
			TunnelReverb->Diffusion = 0.85f;
			TunnelReverb->Gain = 0.5f;
			TunnelReverb->GainHF = 0.55f;
			TunnelReverb->DecayTime = 2.6f;
			TunnelReverb->DecayHFRatio = 0.55f;
			TunnelReverb->ReflectionsGain = 1.2f;
			TunnelReverb->ReflectionsDelay = 0.015f;
			TunnelReverb->LateGain = 1.4f;
			TunnelReverb->LateDelay = 0.03f;
			TunnelReverb->AirAbsorptionGainHF = 0.994f;
		}
		UGameplayStatics::ActivateReverbEffect(W, TunnelReverb, TEXT("TrafficTunnel"), 10.f, 1.f, 0.8f);
	}
	else
	{
		UGameplayStatics::DeactivateReverbEffect(W, TEXT("TrafficTunnel"));
	}
	UE_LOG(LogTemp, Log, TEXT("TRAFFIC_AUDIO tunel: reverberacion %s"), bWant ? TEXT("ON") : TEXT("OFF"));
}

TStatId UTrafficAudioSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTrafficAudioSubsystem, STATGROUP_Tickables);
}

bool UTrafficAudioSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTrafficAudioSubsystem::Deinitialize()
{
	for (UTrafficEngineSynthComponent* C : VoiceComps)
	{
		if (C)
		{
			C->Stop();
		}
	}
	for (UTrafficAmbienceSynthComponent* C : AmbComps)
	{
		if (C)
		{
			C->Stop();
		}
	}
	AmbComps.Reset();
	VoiceComps.Reset();
	VoiceCars.Reset();
	VoiceSilentSec.Reset();
	VoiceLoad.Reset();
	VoicePitch.Reset();
	Host = nullptr;
	Super::Deinitialize();
}

int32 UTrafficAudioSubsystem::GetNumVoicesInUse() const
{
	int32 N = 0;
	for (const TWeakObjectPtr<ATrafficCar>& C : VoiceCars)
	{
		N += C.IsValid() ? 1 : 0;
	}
	return N;
}

void UTrafficAudioSubsystem::EnsureVoices(int32 Count)
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	if (!Host)
	{
		FActorSpawnParameters P;
		P.ObjectFlags |= RF_Transient;
		Host = W->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, P);
		if (!Host)
		{
			return;
		}
		USceneComponent* Root = NewObject<USceneComponent>(Host, TEXT("Root"));
		Host->SetRootComponent(Root);
		Root->RegisterComponent();
	}
	while (VoiceComps.Num() < Count)
	{
		UTrafficEngineSynthComponent* C = NewObject<UTrafficEngineSynthComponent>(Host);
		C->SetUsingAbsoluteLocation(true);
		C->RegisterComponent();
		VoiceComps.Add(C);
		VoiceCars.Add(nullptr);
		VoiceSilentSec.Add(10.f);
		VoiceLoad.Add(0.f);
		VoicePitch.Add(1.f);
	}
}

void UTrafficAudioSubsystem::EnsureAmbience()
{
	if (!Host || AmbComps.Num() == 4)
	{
		return;
	}
	for (int32 q = AmbComps.Num(); q < 4; ++q)
	{
		UTrafficAmbienceSynthComponent* C = NewObject<UTrafficAmbienceSynthComponent>(Host);
		C->Seed = 101u + q * 37u;
		C->SetUsingAbsoluteLocation(true);
		C->RegisterComponent();
		AmbComps.Add(C);
		const float Ang = (q * 90.f + 45.f) * PI / 180.f;
		AmbTargetDir[q] = AmbDir[q] = FVector(FMath::Cos(Ang), FMath::Sin(Ang), 0.f);
	}
}

void UTrafficAudioSubsystem::UpdateAmbienceTargets(const FVector& ListenerLoc)
{
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry)
	{
		return;
	}
	TSet<const ATrafficCar*> Voiced;
	for (const TWeakObjectPtr<ATrafficCar>& V : VoiceCars)
	{
		if (V.IsValid())
		{
			Voiced.Add(V.Get());
		}
	}
	const float MaxD = FMath::Max(1000.f, CVarTrafficAudioAmbienceMaxDistance.GetValueOnGameThread());
	double Power[4] = { 0, 0, 0, 0 }, PowerDist[4] = { 0, 0, 0, 0 };
	FVector Dir[4] = { FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector };
	AmbCarCount = 0;
	for (const ATrafficCar* Car : Registry->GetAllCars())
	{
		if (!IsValid(Car) || Car->IsHidden() || !Car->EngineSound.bEnabled || Voiced.Contains(Car))
		{
			continue;
		}
		const FVector D = (Car->GetActorLocation() - ListenerLoc) * FVector(1.f, 1.f, 0.f);
		const float DistCm = D.Size();
		if (DistCm > MaxD)
		{
			continue;
		}
		const float DistM = FMath::Max(5.f, DistCm / 100.f);
		// Potencia sonora segun la velocidad (rodadura ~ v^2,5; parado solo el ralenti), relativa a un coche a 50 km/h,
		// y caida 1/r^2 (la misma ley que las voces: 1 = un coche en crucero a 5 m).
		const float Kmh = FMath::Abs(Car->GetForwardSpeedKmh());
		const float SourcePower = 0.12f + 0.88f * FMath::Min(FMath::Pow(Kmh / 50.f, 2.5f), 6.f);
		const float W = SourcePower * FMath::Square(5.f / DistM);
		const float Ang = FMath::Atan2(D.Y, D.X);
		const int32 Q = FMath::Clamp((int32)FMath::Floor(FMath::Fmod(Ang + 2.f * PI, 2.f * PI) / (0.5f * PI)), 0, 3);
		Power[Q] += W;
		PowerDist[Q] += W * DistM;
		Dir[Q] += D.GetSafeNormal() * W;
		++AmbCarCount;
	}
	for (int32 q = 0; q < 4; ++q)
	{
		AmbTargetGain[q] = FMath::Sqrt((float)Power[q]);
		const float MeanDistM = Power[q] > 0.0 ? (float)(PowerDist[q] / Power[q]) : 80.f;
		// Absorcion del aire y del suelo: de lejos solo llega el retumbo.
		AmbTargetCutoff[q] = MeanDistM > 20.f ? FMath::Clamp(1500.f * FMath::Pow(20.f / MeanDistM, 0.9f), 200.f, 1500.f) : 1500.f;
		if (!Dir[q].IsNearlyZero())
		{
			AmbTargetDir[q] = Dir[q].GetSafeNormal();
		}
	}
	// Diagnostico en el log (no en pantalla) cada ~5 s.
	if (++AmbLogCounter % 20 == 0)
	{
		UE_LOG(LogTemp, Log, TEXT("TRAFFIC_AUDIO murmullo: %d coches sin voz | ganancia por cuadrante %.3f %.3f %.3f %.3f | agudos hasta %.0f %.0f %.0f %.0f Hz | voces %d"),
			AmbCarCount, AmbTargetGain[0], AmbTargetGain[1], AmbTargetGain[2], AmbTargetGain[3],
			AmbTargetCutoff[0], AmbTargetCutoff[1], AmbTargetCutoff[2], AmbTargetCutoff[3], Voiced.Num());
	}
}

void UTrafficAudioSubsystem::AssignVoices(const FVector& ListenerLoc)
{
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	if (!Registry)
	{
		return;
	}
	const float MaxDist = FMath::Max(500.f, CVarTrafficAudioMaxDistance.GetValueOnGameThread());
	const float MaxD2 = MaxDist * MaxDist;

	// Candidatos: coches visibles (los del pool estan ocultos) dentro del alcance, del mas cercano al mas lejano.
	TArray<TPair<float, ATrafficCar*>> Near;
	for (ATrafficCar* Car : Registry->GetAllCars())
	{
		if (!IsValid(Car) || Car->IsHidden() || !Car->EngineSound.bEnabled)
		{
			continue;
		}
		const float D2 = FVector::DistSquared(Car->GetActorLocation(), ListenerLoc);
		if (D2 <= MaxD2)
		{
			Near.Emplace(D2, Car);
		}
	}
	Near.Sort([](const TPair<float, ATrafficCar*>& A, const TPair<float, ATrafficCar*>& B) { return A.Key < B.Key; });
	const int32 NumWanted = FMath::Min(Near.Num(), VoiceComps.Num());

	TSet<ATrafficCar*> Wanted;
	for (int32 i = 0; i < NumWanted; ++i)
	{
		Wanted.Add(Near[i].Value);
	}
	// Suelta las voces de coches que ya no estan entre los cercanos (se funden a silencio en el Tick).
	TSet<ATrafficCar*> Voiced;
	for (int32 v = 0; v < VoiceCars.Num(); ++v)
	{
		ATrafficCar* Car = VoiceCars[v].Get();
		if (Car && !Wanted.Contains(Car))
		{
			VoiceCars[v] = nullptr;
		}
		else if (Car)
		{
			Voiced.Add(Car);
		}
	}
	// Da voz a los cercanos que no la tienen, usando voces que ya estan en silencio.
	for (int32 i = 0; i < NumWanted; ++i)
	{
		ATrafficCar* Car = Near[i].Value;
		if (Voiced.Contains(Car))
		{
			continue;
		}
		for (int32 v = 0; v < VoiceCars.Num(); ++v)
		{
			if (!VoiceCars[v].IsValid() && VoiceSilentSec[v] > 0.15f)
			{
				VoiceCars[v] = Car;
				VoiceSilentSec[v] = 0.f;
				VoiceLoad[v] = 0.f;
				VoicePitch[v] = 1.f;
				UTrafficEngineSynthComponent* C = VoiceComps[v];
				C->SetVoiceConfig(Car->BuildEngineVoiceConfig());
				C->SetWorldLocation(Car->GetActorLocation());
				C->SetVoiceInput(0.f, 0.f, 0.f, 0.f);
				if (!C->IsPlaying())
				{
					C->Start();
				}
				break;
			}
		}
	}
}

void UTrafficAudioSubsystem::Tick(float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !W->IsGameWorld())
	{
		return;
	}
	const bool bEnabled = CVarTrafficAudioEnable.GetValueOnGameThread() != 0;
	APlayerController* PC = W->GetFirstPlayerController();
	if (!bEnabled || !PC)
	{
		for (int32 v = 0; v < VoiceComps.Num(); ++v)
		{
			VoiceCars[v] = nullptr;
			if (VoiceComps[v] && VoiceComps[v]->IsPlaying())
			{
				VoiceComps[v]->Stop();
			}
		}
		for (UTrafficAmbienceSynthComponent* C : AmbComps)
		{
			if (C && C->IsPlaying())
			{
				C->Stop();
			}
		}
		return;
	}

	EnsureVoices(FMath::Clamp(CVarTrafficAudioVoices.GetValueOnGameThread(), 0, 64));

	// Grabacion de la salida de audio a WAV para analizarla (-TrafficAudioRecord=segundos, empieza a los 5 s).
	RunTime += DeltaTime;
	if (!bRecordChecked)
	{
		bRecordChecked = true;
		FParse::Value(FCommandLine::Get(), TEXT("TrafficAudioRecord="), RecordSec);
	}
	if (RecordSec > 0.f && RecordState == 0 && RunTime > 5.f)
	{
		UAudioMixerBlueprintLibrary::StartRecordingOutput(this, RecordSec);
		RecordState = 1;
		RecordStartTime = RunTime;
		UE_LOG(LogTemp, Display, TEXT("TRAFFIC_AUDIO grabando %.0f s"), RecordSec);
	}
	else if (RecordState == 1 && RunTime - RecordStartTime >= RecordSec)
	{
		const FString Dir = FPaths::ProjectSavedDir() / TEXT("TrafficEngineSound");
		UAudioMixerBlueprintLibrary::StopRecordingOutput(this, EAudioRecordingExportType::WavFile, TEXT("juego"), Dir);
		RecordState = 2;
		UE_LOG(LogTemp, Display, TEXT("TRAFFIC_AUDIO grabado -> %s/juego.wav"), *Dir);
	}

	FVector ListenerLoc, Front, Right;
	PC->GetAudioListenerPosition(ListenerLoc, Front, Right);

	AssignTimer -= DeltaTime;
	if (AssignTimer <= 0.f)
	{
		AssignTimer = 0.25f;
		AssignVoices(ListenerLoc);
		EnsureAmbience();
		UpdateAmbienceTargets(ListenerLoc);
		UpdateTunnelReverb(ListenerLoc);
	}

	// Velocidad del oyente (camara) para el Doppler: con la camara siguiendo a un coche no debe cambiar el tono.
	const FVector ListenerVel = (bHasListener && DeltaTime > KINDA_SMALL_NUMBER) ? (ListenerLoc - LastListenerLoc) / DeltaTime : FVector::ZeroVector;
	LastListenerLoc = ListenerLoc;
	bHasListener = true;

	const float Volume = FMath::Max(0.f, CVarTrafficAudioVolume.GetValueOnGameThread());
	const bool bVolumeChanged = !FMath::IsNearlyEqual(Volume, AppliedVolume);
	AppliedVolume = Volume;
	for (int32 v = 0; v < VoiceComps.Num(); ++v)
	{
		UTrafficEngineSynthComponent* C = VoiceComps[v];
		if (!C)
		{
			continue;
		}
		if (bVolumeChanged)
		{
			C->SetVolumeMultiplier(Volume);
		}
		ATrafficCar* Car = VoiceCars[v].Get();
		if (Car && !Car->IsHidden())
		{
			// El sonido sale del motor (parte delantera), no del centro del coche.
			const FVector Loc = Car->GetActorLocation() + Car->GetActorForwardVector() * (Car->VehicleLengthCm * 0.3f)
				+ FVector(0.f, 0.f, 50.f);
			C->SetWorldLocation(Loc);
			float Rpm = 0.f, Load = 0.f, Kmh = 0.f;
			Car->GetEngineSoundInput(Rpm, Load, Kmh);
			// Carga suavizada (~0,3 s) y comprimida: el controlador de pedales da toques a fondo de un instante que no
			// son "pisar a fondo" y sonaban a coche de carreras.
			VoiceLoad[v] = FMath::FInterpTo(VoiceLoad[v], FMath::Clamp(Load, 0.f, 1.f), DeltaTime, 3.f);
			const float SoundLoad = FMath::Pow(VoiceLoad[v], 1.5f);
			// Doppler: velocidad relativa en la direccion coche -> oyente (m/s), c = 343 m/s.
			const FVector ToListener = (ListenerLoc - Loc).GetSafeNormal();
			const float Vr = FVector::DotProduct(Car->GetVelocity() - ListenerVel, ToListener) / 100.f;
			const float TargetPitch = FMath::Clamp(343.f / FMath::Max(343.f - Vr, 1.f), 0.85f, 1.18f);
			VoicePitch[v] = FMath::FInterpTo(VoicePitch[v], TargetPitch, DeltaTime, 8.f);
			C->SetVoiceInput(Rpm, SoundLoad, Kmh, 1.f, VoicePitch[v]);
		}
		else
		{
			VoiceCars[v] = nullptr;
			C->SetVoiceInput(800.f, 0.f, 0.f, 0.f);
			VoiceSilentSec[v] += DeltaTime;
			if (VoiceSilentSec[v] > 1.f && C->IsPlaying())
			{
				C->Stop();
			}
		}
	}

	// Murmullo del trafico lejano: ganancia muy suavizada (~2 s: con 0,5 s subia y bajaba como olas al entrar y salir
	// coches del cuadrante) y emisor a 30 m en la direccion de su trafico.
	const bool bAmbience = CVarTrafficAudioAmbience.GetValueOnGameThread() != 0;
	const float AmbVolume = Volume * FMath::Max(0.f, CVarTrafficAudioAmbienceVolume.GetValueOnGameThread());
	for (int32 q = 0; q < AmbComps.Num(); ++q)
	{
		UTrafficAmbienceSynthComponent* C = AmbComps[q];
		if (!C)
		{
			continue;
		}
		const float Target = bAmbience ? AmbTargetGain[q] : 0.f;
		AmbGain[q] = FMath::FInterpTo(AmbGain[q], Target, DeltaTime, 0.5f);
		AmbCutoff[q] = FMath::FInterpTo(AmbCutoff[q], AmbTargetCutoff[q], DeltaTime, 0.5f);
		AmbDir[q] = FMath::VInterpNormalRotationTo(AmbDir[q], AmbTargetDir[q], DeltaTime, 90.f);
		C->SetWorldLocation(ListenerLoc + AmbDir[q] * 3000.f);
		if (bVolumeChanged || !C->IsPlaying())
		{
			C->SetVolumeMultiplier(AmbVolume);
		}
		C->SetAmbienceInput(AmbGain[q], AmbCutoff[q]);
		if (AmbGain[q] > 0.002f && !C->IsPlaying())
		{
			C->Start();
		}
		else if (AmbGain[q] <= 0.0005f && Target <= 0.0005f && C->IsPlaying())
		{
			C->Stop();
		}
	}

}
