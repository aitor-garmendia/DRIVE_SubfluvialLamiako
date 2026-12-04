#include "Circuit/TrafficCircuitPopulator.h"
#include "Engine/OverlapResult.h"
#include "DynamicRHI.h"
#include "RenderTimer.h"
#include "HAL/PlatformMemory.h"

#include "EngineUtils.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "HAL/IConsoleManager.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "Components/TrafficRoundaboutController.h"
#include "Components/VehicleListComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "ChaosVehicleMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "VehicleTest/TrafficVehicleTestBench.h"
#include "Circuit/TrafficScenarioRunner.h"
#include "Circuit/TrafficHighwayScenario.h"

// Definido en Benchmark/TrafficBenchmark.cpp (motivo por el que un coche esta parado).
FString TrafficClassifyStoppedCar(const ATrafficCar* Car);

DEFINE_LOG_CATEGORY_STATIC(LogTrafficPopulator, Log, All);

ATrafficCircuitPopulator::ATrafficCircuitPopulator()
{
	PrimaryActorTick.bCanEverTick = false;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ATrafficCircuitPopulator::BeginPlay()
{
	Super::BeginPlay();
	ATrafficCar::ResetMergeStats();

	// Banco de pruebas de dinamica vehicular: sustituye al trafico.
	if (FParse::Param(FCommandLine::Get(), TEXT("TrafficVehicleTest")))
	{
		FActorSpawnParameters P;
		P.Name = TEXT("BancoPruebasVehiculo");
		GetWorld()->SpawnActor<ATrafficVehicleTestBench>(ATrafficVehicleTestBench::StaticClass(), FTransform(FVector(500000.f, 0.f, 0.f)), P);
		return;
	}

	// Escenario pequeno con rastreo por coche: sustituye al trafico.
	FString ScenarioArg;
	const bool bScenario = FParse::Value(FCommandLine::Get(), TEXT("TrafficScenario="), ScenarioArg);

	// Conmutadores de prueba antes de crear los coches: -TrafficLOD=0 (todos con fisica Chaos) y
	// -TrafficPhysicsTuning=0 (valores de los Blueprints, sin el perfil de fisica realista).
	for (const TCHAR* Pair : { TEXT("TrafficLOD=|traffic.LOD.Enable"), TEXT("TrafficPhysicsTuning=|traffic.Physics.Tuning") })
	{
		FString Arg, Var;
		FString(Pair).Split(TEXT("|"), &Arg, &Var);
		int32 Value = 0;
		if (FParse::Value(FCommandLine::Get(), *Arg, Value))
		{
			if (IConsoleVariable* CV = IConsoleManager::Get().FindConsoleVariable(*Var))
			{
				CV->Set(Value, ECVF_SetByCommandline);
				UE_LOG(LogTrafficPopulator, Display, TEXT("%s = %d (linea de comandos)"), *Var, Value);
			}
		}
	}

	if (bScenario)
	{
		// Escenarios de autovia (av*, nivel AutoviaES) o de cruces y glorieta (CircuitoES).
		if (ScenarioArg.StartsWith(TEXT("av")))
		{
			GetWorld()->SpawnActor<ATrafficHighwayScenario>(ATrafficHighwayScenario::StaticClass(), FTransform::Identity);
		}
		else
		{
			GetWorld()->SpawnActor<ATrafficScenarioRunner>(ATrafficScenarioRunner::StaticClass(), FTransform::Identity);
		}
		if (FParse::Param(FCommandLine::Get(), TEXT("TrafficCircuitDiag")))
		{
			GetWorldTimerManager().SetTimer(DiagTimer, this, &ATrafficCircuitPopulator::LogDiagnostics, 0.1f, true);
		}
		return;
	}

	int32 FromCmd = 0;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficCars="), FromCmd) && FromCmd >= 0)
	{
		NumCars = FMath::Clamp(FromCmd, 0, 2000);
	}

	if (bRecoverCrashedCars)
	{
		GetWorldTimerManager().SetTimer(RecoverTimer, this, &ATrafficCircuitPopulator::RecoverCrashedCars, 1.0f, true, 5.0f);
	}

	// Esperar un instante a que las carreteras se registren en la red.
	GetWorldTimerManager().SetTimer(StartTimer, this, &ATrafficCircuitPopulator::Populate, 0.3f, false);
	if (Sources.Num() > 0)
	{
		FParse::Value(FCommandLine::Get(), TEXT("TrafficSourceScale="), SourceScale);
		GetWorldTimerManager().SetTimer(SourceTimer, this, &ATrafficCircuitPopulator::FeedSources, 0.25f, true, 1.0f);
		UE_LOG(LogTrafficPopulator, Display, TEXT("Red abierta: %d entradas, escala de caudal %.2f, maximo %d coches."),
			Sources.Num(), SourceScale, MaxOpenNetworkCars);
	}

	const TCHAR* Cmd = FCommandLine::Get();
	if (FParse::Param(Cmd, TEXT("TrafficCircuitDiag")))
	{
		GetWorldTimerManager().SetTimer(DiagTimer, this, &ATrafficCircuitPopulator::LogDiagnostics, 0.1f, true);
	}

	FString Views;
	if (FParse::Value(Cmd, TEXT("TrafficViews="), Views, false))
	{
		Views.TrimQuotesInline();
		TArray<FString> Items;
		Views.ParseIntoArray(Items, TEXT(";"));
		for (const FString& It : Items)
		{
			TArray<FString> V;
			It.ParseIntoArray(V, TEXT(","));
			if (V.Num() >= 5)
			{
				ShotViews.Add(FTransform(FRotator(FCString::Atof(*V[3]), FCString::Atof(*V[4]), 0.f),
					FVector(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2]))));
			}
		}
		float StartAt = 15.f;
		FParse::Value(Cmd, TEXT("TrafficShotStart="), StartAt);
		if (ShotViews.Num() > 0)
		{
			GetWorldTimerManager().SetTimer(ShotTimer, this, &ATrafficCircuitPopulator::TakeNextShot, 1.5f, true, StartAt);
		}
	}

	FString Perf;
	if (FParse::Value(Cmd, TEXT("TrafficPerf="), Perf, false))
	{
		Perf.TrimQuotesInline();
		TArray<FString> Items;
		Perf.ParseIntoArray(Items, TEXT(";"));
		for (const FString& It : Items)
		{
			TArray<FString> V;
			It.ParseIntoArray(V, TEXT(","));
			if (V.Num() >= 5)
			{
				PerfViews.Add(FTransform(FRotator(FCString::Atof(*V[3]), FCString::Atof(*V[4]), 0.f),
					FVector(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2]))));
			}
		}
		float StartAt = 20.f;
		FParse::Value(Cmd, TEXT("TrafficPerfStart="), StartAt);
		GetWorldTimerManager().SetTimer(PerfTimer, this, &ATrafficCircuitPopulator::PerfTick, StartAt, false);
	}

	FString Trace;
	if (FParse::Value(Cmd, TEXT("TrafficTraza="), Trace, false))
	{
		Trace.TrimQuotesInline();
		TArray<FString> V;
		Trace.ParseIntoArray(V, TEXT(","));
		if (V.Num() >= 3)
		{
			TraceFocus = FVector(FCString::Atof(*V[0]), FCString::Atof(*V[1]), 0.f);
			TraceRadiusCm = FCString::Atof(*V[2]);
			GetWorldTimerManager().SetTimer(TraceTimer, this, &ATrafficCircuitPopulator::LogTrace, 0.2f, true, 5.f);
		}
	}

	FString Video;
	if (FParse::Value(Cmd, TEXT("TrafficVideo="), Video, false))
	{
		Video.TrimQuotesInline();
		TArray<FString> V;
		Video.ParseIntoArray(V, TEXT(","));
		if (V.Num() >= 5)
		{
			VideoView = FTransform(FRotator(FCString::Atof(*V[3]), FCString::Atof(*V[4]), 0.f),
				FVector(FCString::Atof(*V[0]), FCString::Atof(*V[1]), FCString::Atof(*V[2])));
			float Fps = 5.f, StartAt = 30.f, Sec = 300.f;
			FParse::Value(Cmd, TEXT("TrafficVideoFps="), Fps);
			FParse::Value(Cmd, TEXT("TrafficVideoStart="), StartAt);
			FParse::Value(Cmd, TEXT("TrafficVideoSec="), Sec);
			VideoFocus = VideoView.GetLocation();
			FString Foco;
			if (FParse::Value(Cmd, TEXT("TrafficVideoFoco="), Foco, false))
			{
				Foco.TrimQuotesInline();
				TArray<FString> F;
				Foco.ParseIntoArray(F, TEXT(","));
				if (F.Num() >= 3)
				{
					VideoFocus = FVector(FCString::Atof(*F[0]), FCString::Atof(*F[1]), VideoView.GetLocation().Z);
					VideoFocusRadiusCm = FCString::Atof(*F[2]);
				}
			}
			VideoEndSec = StartAt + Sec;
			GetWorldTimerManager().SetTimer(VideoTimer, this, &ATrafficCircuitPopulator::TakeVideoFrame,
				1.f / FMath::Clamp(Fps, 0.5f, 30.f), true, StartAt);
		}
	}
}

void ATrafficCircuitPopulator::TakeVideoFrame()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return;
	}
	if (W->GetTimeSeconds() >= VideoEndSec)
	{
		GetWorldTimerManager().ClearTimer(VideoTimer);
		UE_LOG(LogTrafficPopulator, Display, TEXT("VIDEO fin (%d capturas)"), VideoFrame);
		return;
	}
	if (!bVideoPlaced)
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocation(VideoView.GetLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
		PC->SetControlRotation(VideoView.Rotator());
		bVideoPlaced = true;
		return;
	}
	PC->ConsoleCommand(TEXT("HighResShot 1"));
	UE_LOG(LogTrafficPopulator, Display, TEXT("VIDEO %d t=%.2f%s"), VideoFrame, W->GetTimeSeconds(), *DescribeCarsAround(VideoFocus, VideoFocusRadiusCm));
	++VideoFrame;
}

void ATrafficCircuitPopulator::PerfTick()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return;
	}
	const double Now = FPlatformTime::Seconds();
	constexpr double SettleSec = 6.0;
	constexpr double MeasureSec = 8.0;
	if (!PerfViews.IsValidIndex(PerfIndex) && PerfViewStart > -1.5)
	{
		UE_LOG(LogTrafficPopulator, Display, TEXT("PERF fin"));
		if (FParse::Param(FCommandLine::Get(), TEXT("TrafficPerfSalir")) && GEngine)
		{
			GEngine->Exec(W, TEXT("quit"));
		}
		return;
	}
	if (PerfViewStart < 0.0 && PerfViewStart > -1.5)
	{
		const FTransform& V = PerfViews[PerfIndex];
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocation(V.GetLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
		PC->SetControlRotation(V.Rotator());
		PerfViewStart = Now;
		PerfFrameMs.Reset();
		PerfSums = FVector4(0.0, 0.0, 0.0, 0.0);
	}
	else if (PerfViewStart >= 0.0 && Now - PerfViewStart >= SettleSec)
	{
		// Un fotograma por tick: tiempo real, hilo de juego, hilo de render y GPU.
		PerfFrameMs.Add((Now - PerfLast) * 1000.0);
		PerfSums.X += FPlatformTime::ToMilliseconds(GGameThreadTime);
		PerfSums.Y += FPlatformTime::ToMilliseconds(GRenderThreadTime);
		PerfSums.Z += FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
		if (Now - PerfViewStart >= SettleSec + MeasureSec)
		{
			PerfFrameMs.Sort();
			double Sum = 0.0;
			for (const double Ms : PerfFrameMs)
			{
				Sum += Ms;
			}
			const int32 N = FMath::Max(1, PerfFrameMs.Num());
			int32 Active = 0, Near = 0;
			for (TActorIterator<ATrafficCar> It(W); It; ++It)
			{
				if (It->IsPoolActive())
				{
					++Active;
					Near += FVector::Dist2D(It->GetActorLocation(), PerfViews[PerfIndex].GetLocation()) < 30000.f ? 1 : 0;
				}
			}
			const FPlatformMemoryStats M = FPlatformMemory::GetStats();
			UE_LOG(LogTrafficPopulator, Display, TEXT("PERF vista=%d fps=%.1f ms=%.2f p99=%.2f juego=%.2f render=%.2f gpu=%.2f coches=%d cerca=%d memGB=%.1f t=%.0f"),
				PerfIndex, 1000.0 * N / FMath::Max(1.0, Sum), Sum / N, PerfFrameMs.Num() ? PerfFrameMs[FMath::Min(N - 1, (int32)(0.99 * N))] : 0.0,
				PerfSums.X / N, PerfSums.Y / N, PerfSums.Z / N, Active, Near, M.UsedVirtual / 1073741824.0, W->GetTimeSeconds());
			PC->ConsoleCommand(TEXT("HighResShot 1"));
			++PerfIndex;
			PerfViewStart = -2.0 - Now;	// dejar que se escriba la captura antes de moverse
		}
	}
	if (PerfViewStart < -1.5 && Now + PerfViewStart + 2.0 > 2.0)
	{
		PerfViewStart = -1.0;
	}
	PerfLast = Now;
	GetWorldTimerManager().SetTimerForNextTick(this, &ATrafficCircuitPopulator::PerfTick);
}

void ATrafficCircuitPopulator::LogTrace()
{
	UWorld* W = GetWorld();
	const FString Cars = W ? DescribeCarsAround(TraceFocus, TraceRadiusCm) : FString();
	if (!Cars.IsEmpty())
	{
		UE_LOG(LogTrafficPopulator, Display, TEXT("TRAZA t=%.2f%s"), W->GetTimeSeconds(), *Cars);
	}
}

FString ATrafficCircuitPopulator::DescribeCarsAround(const FVector& Focus, float RadiusCm) const
{
	FString Cars;
	for (TActorIterator<ATrafficCar> It(GetWorld()); It; ++It)
	{
		const ATrafficCar* C = *It;
		if (!C || !C->IsPoolActive() || FVector::Dist2D(C->GetActorLocation(), Focus) > RadiusCm)
		{
			continue;
		}
		float S = 0.f, Lat = 0.f, LaneYaw = 0.f;
		if (C->SplineActor && C->SplineActor->Spline)
		{
			const USplineComponent* Sp = C->SplineActor->Spline;
			const float Key = Sp->FindInputKeyClosestToWorldLocation(C->GetActorLocation());
			S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
			Lat = FVector::Dist2D(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), C->GetActorLocation());
			LaneYaw = Sp->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).Rotation().Yaw;
		}
		const FTrafficCarDiagnostics& D = C->GetDiagnostics();
		Cars += FString::Printf(TEXT(" | %s %s s=%.1f lat=%.2f yaw=%.0f/%.0f kmh=%.1f obj=%.1f sensor=%s@%.0f lider=%.0f pedal=%d freno=%.2f lc=%d evita=%d obst=%.0f cruce=%d xt=%.0f off=%.0f fin=%.0f sigue=%.0f pos=(%.0f,%.0f,%.0f)"),
			*GetNameSafe(C).Replace(TEXT("BP_TrafficCar_"), TEXT("")), *GetNameSafe(C->SplineActor), S / 100.f, Lat / 100.f,
			C->GetActorRotation().Yaw, LaneYaw, C->GetForwardSpeedKmh(), D.TargetKmh, *D.SensorBlocker,
			D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f, D.bHasLeader ? D.LeaderGapCm : -1.f, (int32)D.PedalPath, D.BrakeOut,
			(int32)C->LaneChangeState, C->bMandatoryObstacleAvoidance ? 1 : 0, D.ObstacleKmh, (int32)C->IntersectionDriveState,
			C->LastCrossTrackCm, C->LaneCenterOffsetCm, D.EndOfLaneKmh, D.FollowKmh,
			C->GetActorLocation().X, C->GetActorLocation().Y, C->GetActorLocation().Z);
	}
	return Cars;
}

void ATrafficCircuitPopulator::TakeNextShot()
{
	UWorld* W = GetWorld();
	APlayerController* PC = W ? W->GetFirstPlayerController() : nullptr;
	if (!PC)
	{
		return;
	}
	// Cada vista: colocar (tick), capturar en el siguiente disparo del temporizador.
	static bool bPlaced = false;
	if (ShotIndex >= ShotViews.Num())
	{
		GetWorldTimerManager().ClearTimer(ShotTimer);
		if (GEngine)
		{
			GEngine->Exec(W, TEXT("quit"));
		}
		return;
	}
	const FTransform& V = ShotViews[ShotIndex];
	if (!bPlaced)
	{
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocation(V.GetLocation(), false, nullptr, ETeleportType::TeleportPhysics);
		}
		PC->SetControlRotation(V.Rotator());
		bPlaced = true;
		return;
	}
	PC->ConsoleCommand(TEXT("HighResShot 1"));
	UE_LOG(LogTrafficPopulator, Display, TEXT("Captura %d"), ShotIndex);
	++ShotIndex;
	bPlaced = false;
}

void ATrafficCircuitPopulator::LogDiagnostics()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	// Cada 0,1 s: detectar el inicio de un vuelco y guardar el estado del coche.
	for (TActorIterator<ATrafficCar> It(W); It; ++It)
	{
		ATrafficCar* Car = *It;
		if (!Car || !Car->IsPoolActive() || Car->IsKinematicLOD() || TiltLogged.Contains(Car))
		{
			continue;
		}
		const FRotator R = Car->GetActorRotation();
		if (FMath::Abs(R.Roll) > 15.f || FMath::Abs(R.Pitch) > 15.f)
		{
			TiltLogged.Add(Car);
			UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(Car->GetVehicleMovementComponent());
			const ASplineRoad* Lane = Car->SplineActor;
#if WITH_EDITOR
			const FString LaneName = Lane ? Lane->GetActorLabel() : TEXT("-");
#else
			const FString LaneName = Lane ? Lane->GetName() : TEXT("-");
#endif
			UE_LOG(LogTrafficPopulator, Display, TEXT("INCLINA %s carril=%s kmh=%.1f objetivo=%.1f rot=%s steer=%.2f th=%.2f br=%.2f giro=%d salida=%s tFisica=%.1f pos=%s"),
				*Car->GetName(), *LaneName,
				Car->GetForwardSpeedKmh(), Car->TargetSpeedKmh, *R.ToString(),
				MC ? MC->GetSteeringInput() : 0.f, MC ? MC->GetThrottleInput() : 0.f, MC ? MC->GetBrakeInput() : 0.f,
				(int32)Car->PlannedIntersectionTurn, *GetNameSafe(Car->DesiredExitRoad),
				Car->GetLastPhysicsResumeSec() >= 0.0 ? W->GetTimeSeconds() - Car->GetLastPhysicsResumeSec() : -1.0,
				*Car->GetActorLocation().ToString());
		}
	}
	if (++DiagTick % 50 != 0)
	{
		return;
	}

	int32 Active = 0, Stopped = 0, Crashed = 0, InRing = 0, RingApproachStopped = 0, YieldStopped = 0, Kin = 0;
	double SpeedSum = 0.0;
	TMap<FString, int32> StoppedByLane;
	TMap<FString, int32> AllByLane;
	for (TActorIterator<ATrafficCar> It(W); It; ++It)
	{
		ATrafficCar* Car = *It;
		if (!Car || !Car->IsPoolActive())
		{
			continue;
		}
		++Active;
		const float V = Car->GetForwardSpeedKmh();
		SpeedSum += V;
		if (Car->IsKinematicLOD()) ++Kin;
		const FRotator R = Car->GetActorRotation();
		const ASplineRoad* Lane = Car->SplineActor;
		if (FMath::Abs(R.Roll) > 35.f || FMath::Abs(R.Pitch) > 35.f)
		{
			++Crashed;
			UE_LOG(LogTrafficPopulator, Display, TEXT("VOLCADO %s en %s pos=%s rot=%s"), *Car->GetName(), Lane ? *Lane->GetName() : TEXT("-"),
				*Car->GetActorLocation().ToString(), *R.ToString());
		}
		if (Lane)
		{
#if WITH_EDITOR
			AllByLane.FindOrAdd(Lane->GetActorLabel())++;
#else
			AllByLane.FindOrAdd(Lane->GetName())++;
#endif
		}
		if (Lane && Lane->bIsRoundaboutRing) ++InRing;
		if (V < 1.f)
		{
			++Stopped;
			if (Lane)
			{
				#if WITH_EDITOR
				StoppedByLane.FindOrAdd(Lane->GetActorLabel())++;
#else
				StoppedByLane.FindOrAdd(Lane->GetName())++;
#endif
				if (Lane->bIsRoundaboutApproach) ++RingApproachStopped;
				if (Lane->ApproachRule == ETrafficApproachRule::Yield) ++YieldStopped;
			}
		}
	}
	FString Lanes;
	for (const TPair<FString, int32>& P : StoppedByLane)
	{
		Lanes += FString::Printf(TEXT(" %s=%d"), *P.Key, P.Value);
	}
	// Cabeza de cada acceso a glorieta: por que no entra.
	{
		TMap<const ASplineRoad*, const ATrafficCar*> Head;
		TMap<const ASplineRoad*, float> HeadDist;
		for (TActorIterator<ATrafficCar> It(W); It; ++It)
		{
			const ATrafficCar* Car = *It;
			const ASplineRoad* L = Car ? Car->SplineActor : nullptr;
			if (!Car || !Car->IsPoolActive() || !L || !L->bIsRoundaboutApproach || !L->Spline)
			{
				continue;
			}
			const float D = L->Spline->GetSplineLength() - Car->GetCachedDistanceAlongSpline(L->Spline);
			if (!HeadDist.Contains(L) || D < HeadDist[L])
			{
				HeadDist.Add(L, D);
				Head.Add(L, Car);
			}
		}
		for (const TPair<const ASplineRoad*, const ATrafficCar*>& H : Head)
		{
			const ATrafficCar* C = H.Value;
			const ATrafficRoundaboutController* RBc = H.Key->RoundaboutController;
			UE_LOG(LogTrafficPopulator, Display, TEXT("GLORIETA acceso=%s cabeza=%s dist=%.0f kmh=%.1f permiso=%d stop=%d estado=%d salida=%s linea=%.0f max=%.0f cinem=%d"),
				*H.Key->GetName(), *C->GetName(), HeadDist[H.Key], C->GetForwardSpeedKmh(),
				RBc ? (int32)RBc->HasEnterPermission(C) : -1, RBc ? (int32)RBc->ShouldVehicleStop(C) : -1,
				(int32)C->RoundaboutDriveState, *GetNameSafe(C->DesiredRoundaboutExitRoad),
				H.Key->RoundaboutStopLineDistanceCm, RBc ? RBc->EntryGrantMaxDistanceCm : -1.f, C->IsKinematicLOD() ? 1 : 0);
		}
	}

	// Motivo de cada coche parado y raiz de cada cola (siguiendo la cadena de lideres parados).
	{
		TMap<const ATrafficCar*, FString> Why;
		for (TActorIterator<ATrafficCar> It(W); It; ++It)
		{
			const ATrafficCar* Car = *It;
			if (Car && Car->IsPoolActive() && Car->GetForwardSpeedKmh() < 1.f)
			{
				Why.Add(Car, TrafficClassifyStoppedCar(Car));
			}
		}
		TMap<FString, int32> ByReason;
		TMap<const ATrafficCar*, int32> Roots;
		for (const TPair<const ATrafficCar*, FString>& P : Why)
		{
			ByReason.FindOrAdd(P.Value)++;
			const ATrafficCar* Cur = P.Key;
			TSet<const ATrafficCar*> Seen;
			while (Cur && Why.Contains(Cur) && Why[Cur] == TEXT("COLA") && !Seen.Contains(Cur))
			{
				Seen.Add(Cur);
				Cur = Cur->VehicleLeader;
			}
			Roots.FindOrAdd(Cur && Why.Contains(Cur) && Why[Cur] != TEXT("COLA") ? Cur : P.Key)++;
		}
		FString Reasons;
		for (const TPair<FString, int32>& P : ByReason)
		{
			Reasons += FString::Printf(TEXT(" %s=%d"), *P.Key, P.Value);
		}
		UE_LOG(LogTrafficPopulator, Display, TEXT("PARADOS t=%.0f%s"), W->GetTimeSeconds(), *Reasons);
		Roots.ValueSort([](int32 A, int32 B) { return A > B; });
		int32 Shown = 0;
		for (const TPair<const ATrafficCar*, int32>& R : Roots)
		{
			if (R.Value < 2 || ++Shown > 6)
			{
				continue;
			}
			const ATrafficCar* C = R.Key;
			const FTrafficCarDiagnostics& D = C->GetDiagnostics();
			UE_LOG(LogTrafficPopulator, Display, TEXT("RAIZ %s cola=%d motivo=%s carril=%s pos=%s objetivo=%.1f lider=%s hueco=%.0f liderKmh=%.1f cruce=%.1f glorieta=%.1f obst=%.1f fin=%.1f sensor=%.1f por=%s a=%.0f"),
				*C->GetName(), R.Value, Why.Contains(C) ? *Why[C] : TEXT("?"), C->SplineActor ? *C->SplineActor->GetName() : TEXT("-"),
				*C->GetActorLocation().ToCompactString(), D.TargetKmh, *GetNameSafe(C->VehicleLeader), D.LeaderGapCm, D.LeaderSpeedKmh,
				D.IntersectionKmh, D.RoundaboutKmh, D.ObstacleKmh, D.EndOfLaneKmh, D.SensorKmh, *D.SensorBlocker, D.SensorGapCm);
		}
	}

	FString AllLanes;
	for (const TPair<FString, int32>& P : AllByLane)
	{
		AllLanes += FString::Printf(TEXT(" %s=%d"), *P.Key, P.Value);
	}
	UE_LOG(LogTrafficPopulator, Display, TEXT("CARRILES t=%.0f%s"), W->GetTimeSeconds(), *AllLanes);
	UE_LOG(LogTrafficPopulator, Display, TEXT("DIAG t=%.0f activos=%d cinem=%d vmedia=%.1f parados=%d volcados=%d anillo=%d paradosAccesoGlorieta=%d paradosCeda=%d |%s"),
		W->GetTimeSeconds(), Active, Kin, Active ? SpeedSum / Active : 0.0, Stopped, Crashed, InRing, RingApproachStopped, YieldStopped, *Lanes);
}

static TAutoConsoleVariable<int32> CVarTrafficReport(TEXT("traffic.Informe"), 0,
	TEXT("Cada N segundos escribe en el log los coches parados y por que, los que estan encima de otro y los recolocados. 0 = no."), ECVF_Default);

void ATrafficCircuitPopulator::LogReport()
{
	UWorld* W = GetWorld();
	const float Now = W->GetTimeSeconds();
	TMap<FString, int32> Groups;
	TArray<const ATrafficCar*> Cars;
	int32 Far = 0;
	for (TActorIterator<ATrafficCar> It(W); It; ++It)
	{
		ATrafficCar* Car = *It;
		if (!Car || !Car->IsPoolActive() || Car->IsPlayerControlled())
		{
			StoppedSince.Remove(Car);
			continue;
		}
		Cars.Add(Car);
		Far += Car->IsKinematicLOD() ? 1 : 0;
		if (FMath::Abs(Car->GetForwardSpeedKmh()) > 2.f)
		{
			StoppedSince.Remove(Car);
			continue;
		}
		const float Since = StoppedSince.FindOrAdd(Car, Now);
		if (Now - Since < 15.f || !Car->SplineActor)
		{
			continue;
		}
#if WITH_EDITOR
		const FString Lane = Car->SplineActor->GetActorLabel();
#else
		const FString Lane = Car->SplineActor->GetName();
#endif
		Groups.FindOrAdd(Lane + TEXT(" ") + TrafficClassifyStoppedCar(Car))++;
	}
	const int32 Every = CVarTrafficReport.GetValueOnGameThread();
	if (Every <= 0 || Now < NextReportSec)
	{
		return;
	}
	NextReportSec = Now + Every;
	int32 Over = 0;
	FString Pairs;
	for (int32 i = 0; i < Cars.Num(); ++i)
	{
		for (int32 j = 0; j < i; ++j)
		{
			const FVector D = Cars[i]->GetActorLocation() - Cars[j]->GetActorLocation();
			if (FMath::Abs(D.Z) < 250.0 && D.SizeSquared2D() < FMath::Square(190.0))
			{
				++Over;
				if (Pairs.Len() < 300) { Pairs += FString::Printf(TEXT(" %s+%s"), *GetNameSafe(Cars[i]->SplineActor), *GetNameSafe(Cars[j]->SplineActor)); }
			}
		}
	}
	int32 Total = 0;
	FString Text;
	Groups.ValueSort([](int32 A, int32 B) { return A > B; });
	for (const TPair<FString, int32>& G : Groups)
	{
		Total += G.Value;
		if (Text.Len() < 1500) { Text += FString::Printf(TEXT(" | %s: %d"), *G.Key, G.Value); }
	}
	UE_LOG(LogTrafficPopulator, Display, TEXT("INFORME t=%.0f coches=%d lejos=%d parados_15s=%d encima=%d recolocados=%d choques=%d golpes_pared=%d incorporaciones=%d espera_media=%.1f espera_max=%.0f(%s) cortes=%d%s%s"),
		Now, Cars.Num(), Far, Total, Over, RecoveredCount, ATrafficCar::CarHitCount, ATrafficCar::WorldHitCount,
		ATrafficCar::MergeCountTotal, ATrafficCar::MergeCountTotal ? ATrafficCar::MergeWaitSum / ATrafficCar::MergeCountTotal : 0.0,
		ATrafficCar::MergeWaitMax, *ATrafficCar::MergeWaitMaxLane, ATrafficCar::MergeCutCount, *Pairs, *Text);
	if (!ATrafficCar::HitSummary.IsEmpty())
	{
		UE_LOG(LogTrafficPopulator, Display, TEXT("GOLPES (carril/carril, carril#pared):%s"), *ATrafficCar::HitSummary);
		ATrafficCar::HitSummary.Reset();
	}
}

void ATrafficCircuitPopulator::RecoverCrashedCars()
{
	UWorld* W = GetWorld();
	if (!W)
	{
		return;
	}
	if (CVarTrafficReport.GetValueOnGameThread() > 0)
	{
		LogReport();
	}
	const float Now = W->GetTimeSeconds();
	for (TActorIterator<ATrafficCar> It(W); It; ++It)
	{
		ATrafficCar* Car = *It;
		if (!Car || !Car->IsPoolActive() || Car->IsPlayerControlled())
		{
			continue;
		}
		// Coches que se caen al vacio (mas de 15 m/s hacia abajo o velocidad absurda) o que han quedado muy por debajo de
		// su carril. No estan parados ni volcados, asi que lo de abajo no los ve: seguian cayendo toda la partida y
		// contando en su anillo. Se retiran a los FallenAfterSec.
		bool bFallen = false;
		{
			const FVector Vel = Car->GetVelocity();
			bool bBelowLane = false;
			if (Car->SplineActor && Car->SplineActor->Spline && !Car->IsKinematicLOD())
			{
				const FVector Loc = Car->GetActorLocation();
				const USplineComponent* Sp = Car->SplineActor->Spline;
				const FVector OnLane = Sp->GetLocationAtSplineInputKey(Sp->FindInputKeyClosestToWorldLocation(Loc), ESplineCoordinateSpace::World);
				bBelowLane = Loc.Z < OnLane.Z - FallenBelowLaneCm;
			}
			if (Vel.ContainsNaN() || Vel.Z < -1500.f || Vel.SizeSquared() > FMath::Square(8000.f) || bBelowLane)
			{
				bFallen = true;
				if (!FallenCars.Contains(Car))
				{
					FallenCars.Add(Car, Now);
					const FVector* Last = LastGoodLocation.Find(Car);
					UE_LOG(LogTrafficPopulator, Display, TEXT("CAIDO %s carril=%s ultimo=(%.0f,%.0f,%.0f) ahora=(%.0f,%.0f,%.0f)"),
						*GetNameSafe(Car).Replace(TEXT("BP_TrafficCar_"), TEXT("")), *GetNameSafe(Car->SplineActor),
						Last ? Last->X : 0.0, Last ? Last->Y : 0.0, Last ? Last->Z : 0.0,
						Car->GetActorLocation().X, Car->GetActorLocation().Y, Car->GetActorLocation().Z);
				}
			}
			else if (FMath::Abs(Vel.Z) < 300.f)
			{
				FallenCars.Remove(Car);
				LastGoodLocation.Add(Car, Car->GetActorLocation());
			}
		}
		if (bFallen)
		{
			const float* FallenSince = FallenCars.Find(Car);
			if (FallenSince && Now - *FallenSince >= FallenAfterSec)
			{
				const FString From = GetNameSafe(Car->SplineActor);
				BadSince.Remove(Car);
				FallenCars.Remove(Car);
				LastGoodLocation.Remove(Car);
				// Red abierta: al pool y vuelve a salir por una entrada (no aparece de golpe en medio de la via). Circuito
				// cerrado: no hay entradas, se repone en otro carril para no perder coches.
				const bool bPlaced = Sources.Num() == 0 && PlaceInFreeLane(Car);
				if (!bPlaced)
				{
					Car->DeactivateToPool();
				}
				++RecoveredCount;
				UE_LOG(LogTrafficPopulator, Display, TEXT("RETIRADO %s (caido en %s) -> %s [total %d]"),
					*Car->GetName(), *From, bPlaced ? *GetNameSafe(Car->SplineActor) : TEXT("pool"), RecoveredCount);
			}
			continue;
		}

		const FRotator R = Car->GetActorRotation();
		const bool bFlipped = FMath::Abs(R.Roll) > 60.f || FMath::Abs(R.Pitch) > 60.f;
		bool bOffRoute = false;
		bool bTwisted = false;
		// Quiere avanzar y nadie le corta el paso, pero no se mueve: esta empotrado (p. ej. contra la mediana). Va casi
		// en su carril y derecho, asi que lo demas no lo ve, y bloqueaba la via toda la partida (Eje70D_M0b, 374 s).
		const FTrafficCarDiagnostics& StuckDiag = Car->GetDiagnostics();
		const bool bStuck = !Car->IsKinematicLOD() && FMath::Abs(Car->GetForwardSpeedKmh()) < 1.f && StuckDiag.TargetKmh > 15.f
			&& StuckDiag.SensorBlocker.IsEmpty() && !StuckDiag.bEmergencyState;
		if (!bFlipped && Car->SplineActor && Car->SplineActor->Spline && Car->GetForwardSpeedKmh() < 2.f)
		{
			const FVector Loc = Car->GetActorLocation();
			const float Key = Car->SplineActor->Spline->FindInputKeyClosestToWorldLocation(Loc);
			const FVector OnLane = Car->SplineActor->Spline->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
			bOffRoute = FVector::Dist2D(OnLane, Loc) > 500.f;
			// Parado y atravesado (mas de 45 grados respecto a su carril) tras un choque: no esta volcado ni lejos del
			// carril, pero bloquea a los de detras (el sensor lo ve como obstaculo) y la cola no se disuelve nunca.
			const FVector LaneDir = Car->SplineActor->Spline->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).GetSafeNormal2D();
			bTwisted = FVector::DotProduct(LaneDir, Car->GetActorForwardVector().GetSafeNormal2D()) < 0.7f;
		}
		const bool bMounted = Car->IsMountedOnOtherCar(6.f);
		if (!bFlipped && !bOffRoute && !bTwisted && !bStuck && !bMounted)
		{
			BadSince.Remove(Car);
			continue;
		}
		const float* Since = BadSince.Find(Car);
		if (!Since)
		{
			BadSince.Add(Car, Now);
			continue;
		}
		if (Now - *Since < (bMounted ? 2.f : ((bTwisted || bStuck) && !bFlipped && !bOffRoute ? 2.f * RecoverAfterSec : RecoverAfterSec)))
		{
			continue;
		}
		// A la vista no se esfuma: se espera a que no se este mirando (como mucho 30 s, para no bloquear la via).
		if (const APlayerController* PC = W->GetFirstPlayerController())
		{
			FVector Eye;
			FRotator EyeRot;
			PC->GetPlayerViewPoint(Eye, EyeRot);
			if (!bMounted && Now - *Since < 30.f && Car->WasRecentlyRendered(0.5f) && FVector::Dist(Eye, Car->GetActorLocation()) < 40000.0)
			{
				continue;
			}
		}

		UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);

		// Diagnostico antes de reponerlo: donde esta respecto a su carril, por que no avanza y quien tiene alrededor.
		{
			const auto Short = [](const AActor* A) { return GetNameSafe(A).Replace(TEXT("BP_TrafficCar_"), TEXT("")); };
			FString Around;
			TArray<ATrafficCar*> Close;
			if (Registry)
			{
				Registry->QueryCarsInRadius(Car->GetActorLocation(), 1200.f, Close);
			}
			for (const ATrafficCar* O : Close)
			{
				if (O && O != Car && O->IsPoolActive())
				{
					Around += FString::Printf(TEXT(" %s[%s %.0fcm %.0fkmh cruce=%d]"), *Short(O), *GetNameSafe(O->SplineActor),
						FVector::Dist2D(O->GetActorLocation(), Car->GetActorLocation()), O->GetForwardSpeedKmh(), (int32)O->IntersectionDriveState);
				}
			}
			float S = 0.f, Lateral = 0.f, LaneYaw = 0.f;
			if (Car->SplineActor && Car->SplineActor->Spline)
			{
				const USplineComponent* Sp = Car->SplineActor->Spline;
				const float Key = Sp->FindInputKeyClosestToWorldLocation(Car->GetActorLocation());
				S = Sp->GetDistanceAlongSplineAtSplineInputKey(Key);
				Lateral = FVector::Dist2D(Sp->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World), Car->GetActorLocation());
				LaneYaw = Sp->GetDirectionAtSplineInputKey(Key, ESplineCoordinateSpace::World).Rotation().Yaw;
			}
			// Contra que esta empotrado: lo que toca la caja del coche (algo agrandada y sin el suelo de debajo).
			FString Touching;
			{
				const FBox Box = Car->CalculateComponentsBoundingBoxInLocalSpace(false);
				const FVector Ext = Box.GetExtent();
				FCollisionQueryParams Params(FName(TEXT("TrafficStuck")), false, Car);
				TArray<FOverlapResult> Hits;
				W->OverlapMultiByChannel(Hits,
					Car->GetActorTransform().TransformPosition(FVector(Box.GetCenter().X, Box.GetCenter().Y, Box.Min.Z + 25.f + 0.5f * Ext.Z)),
					Car->GetActorQuat(), ECC_Vehicle,
					FCollisionShape::MakeBox(FVector(Ext.X + 40.f, Ext.Y + 40.f, 0.5f * Ext.Z)), Params);
				for (const FOverlapResult& H : Hits)
				{
					if (H.bBlockingHit && H.GetActor())
					{
						Touching += FString::Printf(TEXT(" %s.%s"), *GetNameSafe(H.GetActor()), *GetNameSafe(H.GetComponent()));
#if WITH_EDITOR
						Touching += FString::Printf(TEXT("(%s)"), *H.GetActor()->GetActorLabel());
#endif
					}
				}
			}
			const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
			UChaosVehicleMovementComponent* Move = Cast<UChaosVehicleMovementComponent>(Car->GetVehicleMovementComponent());
			UE_LOG(LogTrafficPopulator, Display, TEXT("PARADO_FUERA %s carril=%s s=%.0f lateral=%.0f yaw=%.0f yaw_carril=%.0f pos=(%.0f,%.0f) motivo=%s obj=%.1f sensor=%s@%.0f lider=%s cruce=%d salida_deseada=%s z=%.0f pitch=%.0f tipo=%s pedal=%d acel=%.2f freno=%.2f mano=%d marcha=%d lejos=%d toca:%s | cerca:%s"),
				*Short(Car), *GetNameSafe(Car->SplineActor), S, Lateral, Car->GetActorRotation().Yaw, LaneYaw,
				Car->GetActorLocation().X, Car->GetActorLocation().Y, *TrafficClassifyStoppedCar(Car), D.TargetKmh,
				*D.SensorBlocker, D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f,
				*Short(Car->VehicleLeader), (int32)Car->IntersectionDriveState, *GetNameSafe(Car->DesiredExitRoad),
				Car->GetActorLocation().Z, Car->GetActorRotation().Pitch,
				bFlipped ? TEXT("volcado") : (bOffRoute ? TEXT("fuera") : (bTwisted ? TEXT("atravesado") : (bMounted ? TEXT("montado") : TEXT("empotrado")))),
				(int32)D.PedalPath, Move ? Move->GetThrottleInput() : -1.f, Move ? Move->GetBrakeInput() : -1.f,
				Move ? (int32)Move->GetHandbrakeInput() : -1, Move ? Move->GetCurrentGear() : -9, Car->IsKinematicLOD() ? 1 : 0,
				*Touching, *Around);
		}

		const FString From = Car->SplineActor ? Car->SplineActor->GetName() : TEXT("-");
		float S = 0.f;
		if (PlaceInFreeLane(Car, &S))
		{
			++RecoveredCount;
			UE_LOG(LogTrafficPopulator, Display, TEXT("RECUPERADO %s (%s en %s) -> %s s=%.0f [total %d]"),
				*Car->GetName(), bFlipped ? TEXT("volcado") : (bOffRoute ? TEXT("fuera del carril") : (bTwisted ? TEXT("atravesado") : TEXT("empotrado"))), *From,
				*GetNameSafe(Car->SplineActor), S, RecoveredCount);
		}
		BadSince.Remove(Car);
	}
}

bool ATrafficCircuitPopulator::IsSpotFree(const ASplineRoad* Road, float S, float FrontCm, float BackCm, const ATrafficCar* Ignore) const
{
	UWorld* W = GetWorld();
	if (!W || !Road || !Road->Spline)
	{
		return false;
	}
	const FVector P = Road->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
	const FVector Dir = Road->Spline->GetDirectionAtDistanceAlongSpline(S, ESplineCoordinateSpace::World).GetSafeNormal2D();
	const FVector Side(-Dir.Y, Dir.X, 0.0);
	// Posiciones de ahora mismo, no la rejilla del registro: en un mismo fotograma pueden salir muchos coches.
	if (const UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this))
	{
		for (const ATrafficCar* O : Registry->GetAllCars())
		{
			if (!IsValid(O) || O == Ignore || O->IsHidden())
			{
				continue;
			}
			const FVector D = O->GetActorLocation() - P;
			if (FMath::Abs(D.Z) > 400.0)
			{
				continue;
			}
			const double Along = FVector::DotProduct(D, Dir);
			// Por el carril de al lado pasa; atravesado o a menos de un coche, no.
			if ((Along > -BackCm && Along < FrontCm && FMath::Abs(FVector::DotProduct(D, Side)) < 230.0) || D.SizeSquared2D() < FMath::Square(300.0))
			{
				return false;
			}
		}
	}
	// Lo demas que se mueve (otros vehiculos, personas).
	FCollisionQueryParams Params(SCENE_QUERY_STAT(TrafficSpot), false, Ignore);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_Vehicle);
	Objects.AddObjectTypesToQuery(ECC_Pawn);
	return !W->OverlapAnyTestByObjectType(P + FVector(0, 0, 110.f), Dir.Rotation().Quaternion(), Objects,
		FCollisionShape::MakeBox(FVector(280.f, 110.f, 70.f)), Params);
}

bool ATrafficCircuitPopulator::PlaceInFreeLane(ATrafficCar* Car, float* OutS)
{
	// Hueco libre en un carril normal (lejos de los demas coches).
	UWorld* W = GetWorld();
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);
	TArray<ASplineRoad*> Roads;
	for (TActorIterator<ASplineRoad> RIt(W); RIt; ++RIt)
	{
		ASplineRoad* Road = *RIt;
		if (Road && Road->Spline && !Road->bIsRoundaboutRing && !Road->bIsRoundaboutExit && !Road->bIsIntersectionExit
			&& !Road->bIsIntersectionApproach && !Road->bIsRoundaboutApproach && !Road->bIsForcedMergeLane && Road->Spline->GetSplineLength() > 3000.f)
		{
			Roads.Add(Road);
		}
	}
	for (int32 Try = 0; Try < 30 && Roads.Num() > 0; ++Try)
	{
		ASplineRoad* Road = Roads[FMath::RandRange(0, Roads.Num() - 1)];
		const float S = FMath::FRandRange(800.f, Road->Spline->GetSplineLength() - 800.f);
		const FVector P = Road->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World);
		TArray<ATrafficCar*> Near;
		if (Registry)
		{
			Registry->QueryCarsInRadius(P, 2500.f, Near);
		}
		if (Near.Num() > 0 || !IsSpotFree(Road, S, 2500.f, 2500.f, Car))
		{
			continue;
		}
		Car->DeactivateToPool();
		Car->ActivateFromPool(Road, S, nullptr);
		if (OutS)
		{
			*OutS = S;
		}
		return true;
	}
	return false;
}

bool ATrafficCircuitPopulator::ResolveClasses()
{
	if (ResolvedClasses.Num() > 0)
	{
		return true;
	}
	TArray<UClass*> Classes;

	// -TrafficCarClasses=/Game/.../BP_A.BP_A_C,/Game/.../BP_B.BP_B_C (sustituye a la lista)
	FString CmdClasses;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficCarClasses="), CmdClasses, false))
	{
		CmdClasses.TrimQuotesInline();
		TArray<FString> Paths;
		CmdClasses.ParseIntoArray(Paths, TEXT(","));
		for (const FString& Path : Paths)
		{
			if (UClass* C = LoadClass<ATrafficCar>(nullptr, *Path.TrimStartAndEnd()))
			{
				Classes.Add(C);
			}
			else
			{
				UE_LOG(LogTrafficPopulator, Warning, TEXT("TrafficCarClasses: no se pudo cargar %s"), *Path);
			}
		}
	}

	if (Classes.Num() > 0)
	{
		// ya elegidas por linea de comandos
	}
	else if (CarClasses.Num() == 0)
	{
		static const TCHAR* Defaults[] =
		{
			TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism01.BP_TrafficCar_Tourism01_C"),
			TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism02.BP_TrafficCar_Tourism02_C"),
			TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism03.BP_TrafficCar_Tourism03_C"),
			TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Van01.BP_TrafficCar_Van01_C"),
			TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Truck01.BP_TrafficCar_Truck01_C"),
		};
		for (const TCHAR* Path : Defaults)
		{
			if (UClass* C = LoadClass<ATrafficCar>(nullptr, Path))
			{
				Classes.Add(C);
			}
		}
	}
	else
	{
		for (const TSoftClassPtr<ATrafficCar>& Soft : CarClasses)
		{
			if (UClass* C = Soft.LoadSynchronous())
			{
				Classes.Add(C);
			}
		}
	}
	if (Classes.Num() == 0)
	{
		UE_LOG(LogTrafficPopulator, Warning, TEXT("No hay clases de coche que generar."));
		return false;
	}
	ResolvedClasses.Reset();
	for (UClass* C : Classes)
	{
		ResolvedClasses.Add(C);
	}
	return true;

}

ATrafficCar* ATrafficCircuitPopulator::SpawnOrReuseCar(const FTransform& T, FRandomStream& Rng)
{
	UWorld* W = GetWorld();
	if (!W || ResolvedClasses.Num() == 0)
	{
		return nullptr;
	}
	// Reutilizar un coche que ya salio de la red (vuelto al pool, oculto).
	for (int32 i = OwnedCars.Num() - 1; i >= 0; --i)
	{
		ATrafficCar* C = OwnedCars[i].Get();
		if (!C)
		{
			OwnedCars.RemoveAtSwap(i);
			continue;
		}
		if (!C->IsPoolActive())
		{
			return C;
		}
	}
	if (OwnedCars.Num() >= MaxOpenNetworkCars)
	{
		return nullptr;
	}
	UClass* Cls = ResolvedClasses[Rng.RandRange(0, ResolvedClasses.Num() - 1)];
	ATrafficCar* Car = W->SpawnActorDeferred<ATrafficCar>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Car)
	{
		return nullptr;
	}
	Car->bUsePooling = true;
	Car->bAutoActivateOnBeginPlay = false;
	Car->FinishSpawning(T);
	Car->ApplyRoadSpeedProfile(SpeedProfile);
	Car->bRandomizeNextRoad = true;
	OwnedCars.Add(Car);
	return Car;
}

void ATrafficCircuitPopulator::FeedSources()
{
	UWorld* W = GetWorld();
	if (!W || Sources.Num() == 0 || !ResolveClasses())
	{
		return;
	}
	static FRandomStream Rng(RandomSeed + 17);
	const double Now = W->GetTimeSeconds();
	auto NextGap = [&](const FTrafficCircuitSource& Src)
	{
		const double Mean = 3600.0 / FMath::Max(1.0, (double)Src.VehPerHour * SourceScale);
		return FMath::Max(0.6, -Mean * FMath::Loge(FMath::Max(1e-4, (double)Rng.FRand())));
	};
	if (SourceNextTime.Num() != Sources.Num())
	{
		// Un carril al que ya llegan coches (se ha conectado en el editor) no es una entrada; y uno corto que acaba la red es una salida.
		for (TActorIterator<ASplineRoad> It(W); It; ++It)
		{
			for (FTrafficCircuitSource& Src : Sources)
			{
				const bool bExitOnly = It->bOpenEnd && It->NextRoads.IsEmpty() && It->Spline && It->Spline->GetSplineLength() < 3000.f && *It == Src.Lane && !It->bIsForcedMergeLane;
				if (Src.Lane && (It->NextRoads.Contains(Src.Lane) || bExitOnly)) { Src.VehPerHour = 0.f; }
			}
		}
		SourceNextTime.SetNum(Sources.Num());
		for (int32 i = 0; i < Sources.Num(); ++i)
		{
			SourceNextTime[i] = Now + NextGap(Sources[i]) * Rng.FRand();
		}
	}
	for (int32 i = 0; i < Sources.Num(); ++i)
	{
		const FTrafficCircuitSource& Src = Sources[i];
		ASplineRoad* Lane = Src.Lane;
		if (!Lane || !Lane->Spline || Src.VehPerHour <= 0.f || Now < SourceNextTime[i])
		{
			continue;
		}
		const float S = FMath::Min(500.f, Lane->Spline->GetSplineLength() * 0.3f);
		// Sitio libre en el punto de entrada (25 m por delante, 12 m por detras).
		bool bFree = true;
		if (Lane->VehicleList)
		{
			AActor* Prev = nullptr;
			AActor* Next = nullptr;
			Lane->VehicleList->GetNeighborsByDistance(S, Prev, Next);
			float D = 0.f;
			if (Next && Lane->VehicleList->GetDistanceOf(Next, D) && D - S < 2500.f)
			{
				bFree = false;
			}
			if (Prev && Lane->VehicleList->GetDistanceOf(Prev, D) && S - D < 1200.f)
			{
				bFree = false;
			}
		}
		if (!bFree || !IsSpotFree(Lane, S, 1500.f, 1000.f))
		{
			SourceNextTime[i] = Now + 0.5;
			continue;
		}
		const FTransform T(Lane->Spline->GetRotationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World),
			Lane->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));
		ATrafficCar* Car = SpawnOrReuseCar(T, Rng);
		if (!Car)
		{
			SourceNextTime[i] = Now + 1.0;
			continue;
		}
		Car->ActivateFromPool(Lane, S, nullptr);
		Car->SetInitialForwardSpeed(FMath::Min(Lane->LaneSpeedLimitKmh, 50.f) * 0.7f / 0.036f);
		++SourceSpawned;
		SourceNextTime[i] = Now + NextGap(Src);
	}
}

void ATrafficCircuitPopulator::Populate()
{
	UWorld* W = GetWorld();
	if (!W || NumCars <= 0)
	{
		return;
	}

	if (!ResolveClasses())
	{
		return;
	}
	const TArray<TObjectPtr<UClass>>& Classes = ResolvedClasses;

	// Huecos candidatos en los carriles normales y en el principio de los accesos.
	struct FSlot { ASplineRoad* Road; float S; };
	TArray<FSlot> Slots;
	for (TActorIterator<ASplineRoad> It(W); It; ++It)
	{
		ASplineRoad* Road = *It;
		if (!Road || !Road->Spline || Road->bIsRoundaboutRing || Road->bIsRoundaboutExit || Road->bIsIntersectionExit)
		{
			continue;
		}
		const float Len = Road->Spline->GetSplineLength();
		const bool bApproach = Road->bIsIntersectionApproach || Road->bIsRoundaboutApproach;
		const float End = Len - (bApproach ? ApproachEndMarginCm : 800.f);
		for (float S = 800.f; S <= End; S += MinSpacingCm)
		{
			Slots.Add({ Road, S });
		}
	}

	if (Slots.IsEmpty() && PopulateRetries++ < 15)
	{
		// El nivel de trafico se carga aparte y en un mapa pesado sus carriles pueden no estar aun a la vista.
		FTimerHandle Retry;
		GetWorldTimerManager().SetTimer(Retry, this, &ATrafficCircuitPopulator::Populate, 2.f, false);
		return;
	}

	FRandomStream Rng(RandomSeed);
	for (int32 i = Slots.Num() - 1; i > 0; --i)
	{
		Slots.Swap(i, Rng.RandRange(0, i));
	}

	int32 Spawned = 0;
	int32 Busy = 0;
	for (const FSlot& Slot : Slots)
	{
		if (Spawned >= NumCars)
		{
			break;
		}
		if (!IsSpotFree(Slot.Road, Slot.S, 1200.f, 1200.f))
		{
			++Busy;
			continue;
		}
		const FTransform T(
			Slot.Road->Spline->GetRotationAtDistanceAlongSpline(Slot.S, ESplineCoordinateSpace::World),
			Slot.Road->Spline->GetLocationAtDistanceAlongSpline(Slot.S, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));

		UClass* Cls = Classes[Rng.RandRange(0, Classes.Num() - 1)];
		ATrafficCar* Car = W->SpawnActorDeferred<ATrafficCar>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Car)
		{
			continue;
		}
		Car->bUsePooling = true;
		Car->bAutoActivateOnBeginPlay = false;
		Car->FinishSpawning(T);
		Car->ApplyRoadSpeedProfile(SpeedProfile);
		// Salida aleatoria en cada bifurcacion: sin esto todos tomaban NextRoads[0] y en el cruce en T nadie giraba.
		Car->bRandomizeNextRoad = true;
		Car->ActivateFromPool(Slot.Road, Slot.S, nullptr);
		OwnedCars.Add(Car);
		++Spawned;
	}

	UE_LOG(LogTrafficPopulator, Display, TEXT("Circuito: %d coches generados (%d huecos posibles, %d ya ocupados)."), Spawned, Slots.Num(), Busy);
}
