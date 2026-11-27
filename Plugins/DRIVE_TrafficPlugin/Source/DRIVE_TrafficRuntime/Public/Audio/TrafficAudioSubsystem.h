// Sonido del trafico: un numero fijo de voces de motor (UTrafficEngineSynthComponent) que se reparten entre los coches
// mas cercanos al oyente. Con cientos de coches solo suenan los proximos; el resto no gasta audio.
// Consola: traffic.Audio.Enable 0/1, traffic.Audio.Voices N, traffic.Audio.MaxDistance cm.

#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "TrafficAudioSubsystem.generated.h"

class ATrafficCar;
class UTrafficEngineSynthComponent;
class UTrafficAmbienceSynthComponent;

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficAudioSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void Deinitialize() override;

	/** Coches con voz ahora mismo (diagnostico). */
	int32 GetNumVoicesInUse() const;

private:
	void EnsureVoices(int32 Count);
	void AssignVoices(const FVector& ListenerLoc);
	/** Suma los coches sin voz por cuadrantes (energia segun velocidad y distancia) para el murmullo lejano. */
	void UpdateAmbienceTargets(const FVector& ListenerLoc);
	void EnsureAmbience();
	/** Reverberacion de tunel mientras el oyente esta dentro de una ATrafficTunnelZone. */
	void UpdateTunnelReverb(const FVector& ListenerLoc);

	UPROPERTY(Transient)
	TObjectPtr<class UReverbEffect> TunnelReverb;
	bool bTunnelReverbOn = false;

	UPROPERTY(Transient)
	TObjectPtr<AActor> Host;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UTrafficEngineSynthComponent>> VoiceComps;

	/** Murmullo del trafico lejano: un emisor por cuadrante alrededor del oyente. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTrafficAmbienceSynthComponent>> AmbComps;
	float AmbTargetGain[4] = { 0.f, 0.f, 0.f, 0.f };
	float AmbTargetCutoff[4] = { 2500.f, 2500.f, 2500.f, 2500.f };
	FVector AmbTargetDir[4];
	float AmbGain[4] = { 0.f, 0.f, 0.f, 0.f };
	float AmbCutoff[4] = { 2500.f, 2500.f, 2500.f, 2500.f };
	FVector AmbDir[4];
	int32 AmbCarCount = 0;
	int32 AmbLogCounter = 0;

	TArray<TWeakObjectPtr<ATrafficCar>> VoiceCars;
	TArray<float> VoiceSilentSec;
	TArray<float> VoiceLoad;
	TArray<float> VoicePitch;
	FVector LastListenerLoc = FVector::ZeroVector;
	bool bHasListener = false;
	float AssignTimer = 0.f;
	float RunTime = 0.f;
	float RecordSec = 0.f;
	float RecordStartTime = 0.f;
	int32 RecordState = 0;
	bool bRecordChecked = false;
	float AppliedVolume = -1.f;
};
