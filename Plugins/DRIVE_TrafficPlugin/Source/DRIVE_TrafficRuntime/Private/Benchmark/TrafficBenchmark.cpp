// Benchmark del sistema de trafico.
//
// Uso (consola, en cualquier nivel vacio con PIE/-game):
//     traffic.Benchmark Cars=300 Warmup=8 Duration=20 Quit=0
//
// Genera por codigo un "nivel" de pruebas: suelo + autovia circular de 3 carriles (radio 1 km,
// 4 tramos encadenados por carril) y N coches del pool. Mide tres fases:
//     1) LOD desactivado (todo con fisica Chaos)  -> referencia
//     2) LOD activado (cinematico lejos del punto de vista)
//     3) Todo cinematico forzado (validacion del modelo cinematico)
//     4) LOD desactivado otra vez (descarta sesgo por orden de fases)
// (precedidas de una fase BASELINE sin coches: coste del motor vacio)
// y escribe un CSV por frame y un resumen en Saved/TrafficBenchmark/.
//
// Para resultados reproducibles ejecutar con paso fijo:  -benchmark -fps=30

#if !UE_BUILD_SHIPPING

#include "CoreMinimal.h"
#include "Tickable.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "EngineUtils.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SplineComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/DateTime.h"

#include "ChaosVehicleMovementComponent.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/VehicleListComponent.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficBenchmark, Log, All);

namespace TrafficBenchmark
{
	/** NewPedals=1: usar el controlador de pedales experimental por aceleracion (comparacion A/B). */
	static bool GTrafficBenchNewPedals = false;

	struct FFrameSample
	{
		float FrameMs = 0.f;
		int32 NumKinematic = 0;
	};

	struct FPhaseResult
	{
		FString Name;
		TArray<FFrameSample> Frames;

		// Validacion (muestreada durante la medicion)
		double SpeedSumKmh = 0.0;
		int64 SpeedSamples = 0;
		double TargetSumKmh = 0.0;
		double SpeedPhysSum = 0.0, TargetPhysSum = 0.0; int64 PhysSamples = 0;
		double SpeedKinSum = 0.0, TargetKinSum = 0.0; int64 KinSamples = 0;
		double LatErrPhysSum = 0.0;
		int64 LatErrPhysSamples = 0;
		float LatErrPhysMax = 0.f;
		double LatErrKinSum = 0.0;
		int64 LatErrKinSamples = 0;
		float LatErrKinMax = 0.f;
		int32 StuckAtEnd = 0;
		int32 FallenAtEnd = 0;
		int32 ActiveAtEnd = 0;

		// Comportamiento
		double AccelAbsSum = 0.0; int64 AccelSamples = 0;
		TArray<float> JerkAbs;
		int64 CarFrames = 0;
		int64 HardBrakeCarFrames = 0;     // a < -4 m/s2
		int64 TTCBrakeCarFrames = 0;      // frenazo de emergencia por TTC/hueco
		TArray<float> HeadwaySec;
		int32 LaneChanges = 0;
		TSet<const ATrafficCar*> Crashed;
		float MeasuredSec = 0.f;
		TMap<FString, int32> StuckReasons;
		TMap<FString, int32> QueueRoots;
		int32 QueueCycles = 0;
		int64 HardBrakeByPath[8] = {};
		int64 BrakeHighByPath[8] = {};
	};

	struct FCarTrack
	{
		bool bHasPrev = false;
		bool bHasPrevAccel = false;
		float PrevSpeedMs = 0.f;
		float PrevAccel = 0.f;
		ELaneChangeState PrevLaneState = ELaneChangeState::None;
		float LastLatErrCm = 0.f;
		float MaxLatErrCm = 0.f;
		double LastLaneChangeEndSec = -1000.0;
		uint8 PrevPedalPath = 0;
	};

	/** Inclinacion/derrape: coche volcado, de lado o muy fuera de su carril. */
	static bool IsCrashed(const ATrafficCar* Car, float LateralErrCm)
	{
		const FRotator R = Car->GetActorRotation();
		return FMath::Abs(R.Roll) > 35.f || FMath::Abs(R.Pitch) > 35.f || LateralErrCm > 300.f;
	}

	static float LateralErrorCm(const ATrafficCar* Car)
	{
		if (!Car->SplineActor || !Car->SplineActor->Spline || Car->HasLaneActivity())
		{
			return 0.f;
		}
		const FVector Loc = Car->GetActorLocation();
		const FVector P = Car->SplineActor->Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World);
		return FVector::Dist2D(P, Loc);
	}

	/** Motivo por el que un coche parado (< 1 km/h) esta parado. */
	static FString ClassifyStopped(const ATrafficCar* Car)
	{
		const FTrafficCarDiagnostics& D = Car->GetDiagnostics();

		if (D.bEmergencyState) return TEXT("AVERIA");
		if (IsCrashed(Car, LateralErrorCm(Car))) return TEXT("ACCIDENTADO");
		if (D.Frame + 5 < GFrameCounter) return TEXT("SIN_TICK");
		if (D.bTickEarlyExit) return TEXT("TICK_INTERRUMPIDO");
		if (D.TargetKmh > 3.f) return TEXT("QUIERE_AVANZAR_BLOQUEADO");
		if (D.bEndStop) return TEXT("FIN_DE_CARRIL");
		if (D.bEmergencyBrake) return TEXT("FRENAZO_TTC");
		if (D.bMergeYieldBrake) return TEXT("CEDE_INCORPORACION");
		if (D.bObstacleEmergencyStop || D.bObstacleStopZone || D.bObstacleQueueWaiting) return TEXT("OBSTACULO");
		if (D.bManagedIntersectionStop) return TEXT("CRUCE");
		if (D.bRoundaboutStop) return TEXT("ROTONDA");

		struct FTerm { const TCHAR* Name; float Kmh; };
		const FTerm Terms[] =
		{
			{ TEXT("SIGUE_LIDER"), D.FollowKmh },
			{ TEXT("FIN_DE_CARRIL"), D.EndOfLaneKmh },
			{ TEXT("CURVATURA"), D.CurvatureKmh },
			{ TEXT("OBSTACULO"), D.ObstacleKmh },
			{ TEXT("CRUCE"), D.IntersectionKmh },
			{ TEXT("ROTONDA"), D.RoundaboutKmh },
			{ TEXT("SENSOR"), D.SensorKmh },
		};
		const FTerm* Min = &Terms[0];
		for (const FTerm& T : Terms)
		{
			if (T.Kmh < Min->Kmh) Min = &T;
		}

		if (Min->Kmh <= 3.f && FCString::Strcmp(Min->Name, TEXT("SIGUE_LIDER")) == 0)
		{
			if (!D.bHasLeader) return TEXT("SIGUE_LIDER_SIN_LIDER");
			return D.LeaderSpeedKmh < 1.f ? TEXT("COLA") : TEXT("LIDER_EN_MARCHA_PERO_PARADO");
		}
		if (Min->Kmh <= 3.f) return Min->Name;
		if (D.bCooperatingAtMerge) return TEXT("COOPERA_INCORPORACION");
		if (D.bCloseLeaderFullStop) return TEXT("LIDER_DEMASIADO_CERCA");
		if (D.bPostTransitionCap) return TEXT("LIMITE_TRAS_TRANSICION");
		return TEXT("OTRO");
	}

	static FString MapToString(const TMap<FString, int32>& M)
	{
		TArray<TPair<FString, int32>> Items;
		for (const TPair<FString, int32>& P : M) Items.Add(P);
		Items.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
		FString Out;
		for (const TPair<FString, int32>& P : Items)
		{
			Out += FString::Printf(TEXT("%s%s=%d"), Out.IsEmpty() ? TEXT("") : TEXT(" "), *P.Key, P.Value);
		}
		return Out.IsEmpty() ? TEXT("-") : Out;
	}

	static float Percentile(TArray<float> Values, float P)
	{
		if (Values.Num() == 0)
		{
			return 0.f;
		}
		Values.Sort();
		const int32 Index = FMath::Clamp(FMath::RoundToInt(P * (Values.Num() - 1)), 0, Values.Num() - 1);
		return Values[Index];
	}

	class FRunner : public FTickableGameObject
	{
	public:
		FRunner(UWorld* InWorld, int32 InNumCars, float InWarmup, float InDuration, bool bInQuit, bool bInProfile, bool bInPlayOnly = false)
			: World(InWorld), NumCars(InNumCars), WarmupSec(InWarmup), DurationSec(InDuration), bQuit(bInQuit), bProfile(bInProfile), bPlayOnly(bInPlayOnly)
		{
		}

		virtual TStatId GetStatId() const override { RETURN_QUICK_DECLARE_CYCLE_STAT(FTrafficBenchmarkRunner, STATGROUP_Tickables); }
		virtual bool IsTickable() const override { return World.IsValid() && !bFinished; }
		virtual bool IsTickableWhenPaused() const override { return false; }
		virtual ETickableTickType GetTickableTickType() const override { return ETickableTickType::Conditional; }

		bool IsFinished() const { return bFinished; }

		virtual void Tick(float DeltaTime) override
		{
			UWorld* W = World.Get();
			if (!W)
			{
				bFinished = true;
				return;
			}

			const double Now = FPlatformTime::Seconds();
			const float FrameMs = LastWallTime > 0.0 ? float((Now - LastWallTime) * 1000.0) : 0.f;
			LastWallTime = Now;

			switch (Stage)
			{
			case EStage::Build:
				BuildScene(W);
				if (bPlayOnly)
				{
					// Solo escena + coches con la configuracion normal del proyecto (LOD segun
					// cvars/ajustes). Sin fases, sin medir y sin tocar cvars.
					SpawnCars(W);
					if (UTrafficVehicleRegistrySubsystem* Reg = UTrafficVehicleRegistrySubsystem::Get(W))
					{
						Reg->RequestLODUpdate();
					}
					UE_LOG(LogTrafficBenchmark, Display, TEXT("Modo play: %d coches circulando (sin benchmark)."), Cars.Num());
					Stage = EStage::Done;
					bFinished = true;
					break;
				}
				StartPhase(W, 0); // BASELINE sin coches; se generan al acabar
				break;

			case EStage::Warmup:
				if (W->GetTimeSeconds() - PhaseStartSimTime >= (PhaseIndex == 0 ? 2.f : WarmupSec))
				{
					Stage = EStage::Measure;
					PhaseStartSimTime = W->GetTimeSeconds();
					SampleTimer = 0.f;

					// Perfil jerarquico medio de 150 frames en el log (stats del motor).
					if (bProfile && (PhaseIndex == 1 || PhaseIndex == 3) && GEngine)
					{
						UE_LOG(LogTrafficBenchmark, Display, TEXT("PROFILE_BEGIN %s"), *Results.Last().Name);
						GEngine->Exec(W, TEXT("stat dumpave -num=150 -ms=0.05"));
					}
				}
				break;

			case EStage::Measure:
			{
				FPhaseResult& R = Results.Last();
				FFrameSample S;
				S.FrameMs = FrameMs;
				if (UTrafficVehicleRegistrySubsystem* Reg = UTrafficVehicleRegistrySubsystem::Get(W))
				{
					S.NumKinematic = Reg->GetNumKinematicCars();
				}
				R.Frames.Add(S);
				UpdateBehavior(R, DeltaTime);

				SampleTimer -= DeltaTime;
				if (SampleTimer <= 0.f)
				{
					SampleTimer = 0.5f;
					SampleValidation(R, false);
				}

				if (W->GetTimeSeconds() - PhaseStartSimTime >= (PhaseIndex == 0 ? FMath::Min(DurationSec, 5.f) : DurationSec))
				{
					SampleValidation(R, true);
					AnalyzeStuck(R);
					LogPhase(R);

					if (PhaseIndex == 0)
					{
						SpawnCars(W);
					}

					if (PhaseIndex + 1 < NumPhases)
					{
						StartPhase(W, PhaseIndex + 1);
					}
					else
					{
						Finish(W);
					}
				}
				break;
			}

			default:
				break;
			}
		}

	private:
		enum class EStage : uint8 { Build, Warmup, Measure, Done };

		static constexpr int32 NumLanes = 3;
		static constexpr int32 NumSegments = 4;
		static constexpr int32 NumPhases = 5;
		static constexpr float RadiusCm = 100000.f;   // 1 km (carril derecho)
		static constexpr float LaneWidthCm = 350.f;

		TWeakObjectPtr<UWorld> World;
		int32 NumCars = 300;
		float WarmupSec = 8.f;
		float DurationSec = 20.f;
		bool bQuit = false;
		bool bProfile = false;
		bool bPlayOnly = false;

		EStage Stage = EStage::Build;
		int32 PhaseIndex = 0;
		float PhaseStartSimTime = 0.f;
		float SampleTimer = 0.f;
		double LastWallTime = 0.0;
		bool bFinished = false;

		TArray<ASplineRoad*> Lanes[NumLanes];
		TArray<TWeakObjectPtr<ATrafficCar>> Cars;
		TArray<FCarTrack> Tracks;
		TArray<FPhaseResult> Results;
		FString StuckCsv;
		FString CrashCsv;

		int32 SavedLODEnable = -1;
		int32 SavedForceKinematic = 0;
		bool bCVarsSaved = false;

		static IConsoleVariable* CVar(const TCHAR* Name)
		{
			return IConsoleManager::Get().FindConsoleVariable(Name);
		}

		void SetLODCVars(int32 Enable, int32 Force)
		{
			IConsoleVariable* E = CVar(TEXT("traffic.LOD.Enable"));
			IConsoleVariable* F = CVar(TEXT("traffic.LOD.ForceKinematic"));
			if (!bCVarsSaved)
			{
				SavedLODEnable = E ? E->GetInt() : -1;
				SavedForceKinematic = F ? F->GetInt() : 0;
				bCVarsSaved = true;
			}
			if (E) E->Set(Enable, ECVF_SetByConsole);
			if (F) F->Set(Force, ECVF_SetByConsole);
		}

		void RestoreCVars()
		{
			if (!bCVarsSaved)
			{
				return;
			}
			if (IConsoleVariable* E = CVar(TEXT("traffic.LOD.Enable"))) E->Set(SavedLODEnable, ECVF_SetByConsole);
			if (IConsoleVariable* F = CVar(TEXT("traffic.LOD.ForceKinematic"))) F->Set(SavedForceKinematic, ECVF_SetByConsole);
			bCVarsSaved = false;
		}

		// ---------------- Escena ----------------

		void BuildScene(UWorld* W)
		{
			// Suelo: cubo basico escalado (colision de caja, tipo WorldStatic).
			if (UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
			{
				FActorSpawnParameters P;
				P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				AStaticMeshActor* Ground = W->SpawnActor<AStaticMeshActor>(FVector(0.f, 0.f, -50.f), FRotator::ZeroRotator, P);
				if (Ground)
				{
					UStaticMeshComponent* SMC = Ground->GetStaticMeshComponent();
					SMC->SetMobility(EComponentMobility::Movable);
					SMC->SetStaticMesh(Cube);
					SMC->SetWorldScale3D(FVector(3000.f, 3000.f, 1.f)); // 3 km x 3 km x 1 m
					SMC->SetCollisionProfileName(TEXT("BlockAll"));
				}
			}

			// Iluminacion (si el nivel no trae): sol + atmosfera + luz de cielo en tiempo real.
			if (!TActorIterator<ADirectionalLight>(W))
			{
				FActorSpawnParameters LP;
				LP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

				if (ADirectionalLight* Sun = W->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-40.f, 30.f, 0.f), LP))
				{
					if (UDirectionalLightComponent* DLC = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
					{
						DLC->SetMobility(EComponentMobility::Movable);
						DLC->SetAtmosphereSunLight(true);
						DLC->SetIntensity(10.f);
					}
				}

				// ASkyAtmosphere no esta exportado (sin ENGINE_API): se instancia por nombre de clase.
				if (UClass* SkyAtmoClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.SkyAtmosphere")))
				{
					W->SpawnActor(SkyAtmoClass, &FTransform::Identity, LP);
				}

				if (ASkyLight* Sky = W->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, LP))
				{
					if (USkyLightComponent* SLC = Sky->GetLightComponent())
					{
						SLC->SetMobility(EComponentMobility::Movable);
						SLC->bRealTimeCapture = true;
						SLC->RecaptureSky();
					}
				}
			}

			// Carriles: sentido antihorario (angulo creciente). En UE (mano izquierda) la
			// derecha del conductor apunta al centro: carril derecho = radio interior.
			const ETrafficLaneSide Sides[NumLanes] = { ETrafficLaneSide::RightMost, ETrafficLaneSide::Middle, ETrafficLaneSide::LeftMost };

			for (int32 L = 0; L < NumLanes; ++L)
			{
				const float R = RadiusCm + L * LaneWidthCm;

				for (int32 Seg = 0; Seg < NumSegments; ++Seg)
				{
					const float A0 = (2.f * PI) * Seg / NumSegments;
					const float A1 = (2.f * PI) * (Seg + 1) / NumSegments;

					const FVector Start(R * FMath::Cos(A0), R * FMath::Sin(A0), 0.f);
					const FTransform T(FRotator::ZeroRotator, Start);

					ASplineRoad* Road = W->SpawnActorDeferred<ASplineRoad>(
						ASplineRoad::StaticClass(), T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
					if (!Road)
					{
						continue;
					}

					Road->LaneSide = Sides[L];
					Road->LaneSpeedLimitKmh = 100.f;
					Road->bOverrideSpeedLimit = true;

					USplineComponent* S = Road->Spline;
					S->ClearSplinePoints(false);
					constexpr int32 NumPts = 13;
					for (int32 i = 0; i < NumPts; ++i)
					{
						const float A = FMath::Lerp(A0, A1, float(i) / (NumPts - 1));
						S->AddSplinePoint(FVector(R * FMath::Cos(A), R * FMath::Sin(A), 0.f), ESplineCoordinateSpace::World, false);
					}
					S->UpdateSpline();

					Lanes[L].Add(Road);
				}
			}

			// Grafo: siguiente tramo y carriles paralelos (antes de BeginPlay, que registra la red).
			for (int32 L = 0; L < NumLanes; ++L)
			{
				for (int32 Seg = 0; Seg < Lanes[L].Num(); ++Seg)
				{
					ASplineRoad* Road = Lanes[L][Seg];
					Road->NextRoads = { Lanes[L][(Seg + 1) % Lanes[L].Num()] };
					Road->RightParallel = (L > 0) ? Lanes[L - 1][Seg] : nullptr;
					Road->LeftParallel = (L + 1 < NumLanes) ? Lanes[L + 1][Seg] : nullptr;
				}
			}

			for (int32 L = 0; L < NumLanes; ++L)
			{
				for (ASplineRoad* Road : Lanes[L])
				{
					Road->FinishSpawning(Road->GetActorTransform());
				}
			}

			// Punto de vista: junto a la autovia (15 m fuera del carril izquierdo), a 5 m de altura.
			for (FConstPlayerControllerIterator It = W->GetPlayerControllerIterator(); It; ++It)
			{
				if (APlayerController* PC = It->Get())
				{
					if (APawn* Pawn = PC->GetPawn())
					{
						const FVector ViewPos(RadiusCm + NumLanes * LaneWidthCm + 1500.f, 0.f, 500.f);
						Pawn->SetActorLocation(ViewPos);
						PC->SetControlRotation(FRotator(-10.f, 180.f, 0.f));
					}
				}
			}
		}

		void SpawnCars(UWorld* W)
		{
			static const TCHAR* ClassPaths[] =
			{
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism01.BP_TrafficCar_Tourism01_C"),
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism02.BP_TrafficCar_Tourism02_C"),
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism03.BP_TrafficCar_Tourism03_C"),
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Tourism01.BP_TrafficCar_Tourism01_C"),
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Van01.BP_TrafficCar_Van01_C"),
				TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_Truck01.BP_TrafficCar_Truck01_C"),
			};

			TArray<UClass*> Classes;
			for (const TCHAR* Path : ClassPaths)
			{
				if (UClass* C = LoadClass<ATrafficCar>(nullptr, Path))
				{
					Classes.Add(C);
				}
				else
				{
					UE_LOG(LogTrafficBenchmark, Warning, TEXT("No se pudo cargar %s"), Path);
				}
			}
			if (Classes.Num() == 0)
			{
				Classes.Add(ATrafficCar::StaticClass());
			}

			FRandomStream Rng(1234);
			const int32 CarsPerLane = FMath::DivideAndRoundUp(NumCars, NumLanes);

			int32 Spawned = 0;
			for (int32 L = 0; L < NumLanes && Spawned < NumCars; ++L)
			{
				if (Lanes[L].Num() == 0)
				{
					continue;
				}

				const float SegLen = Lanes[L][0]->Spline->GetSplineLength();
				const float LaneLen = SegLen * Lanes[L].Num();

				for (int32 i = 0; i < CarsPerLane && Spawned < NumCars; ++i)
				{
					const float P = LaneLen * (float(i) + 0.5f * L / NumLanes) / CarsPerLane;
					const int32 Seg = FMath::Clamp(int32(P / SegLen), 0, Lanes[L].Num() - 1);
					const float S = FMath::Clamp(P - Seg * SegLen, 200.f, SegLen - 200.f);
					ASplineRoad* Road = Lanes[L][Seg];

					const FTransform T(
						Road->Spline->GetRotationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World),
						Road->Spline->GetLocationAtDistanceAlongSpline(S, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));

					UClass* Cls = Classes[Rng.RandRange(0, Classes.Num() - 1)];
					ATrafficCar* Car = W->SpawnActorDeferred<ATrafficCar>(
						Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
					if (!Car)
					{
						continue;
					}

					Car->bUsePooling = true;
					Car->bAutoActivateOnBeginPlay = false;
					Car->FinishSpawning(T);

					Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Highway);
					if (GTrafficBenchNewPedals)
					{
						Car->bUseFeedforwardPedalController = true;
					}
					Car->ActivateFromPool(Road, S, nullptr);

					Cars.Add(Car);
					Tracks.AddDefaulted();
					++Spawned;
				}
			}

			UE_LOG(LogTrafficBenchmark, Display, TEXT("Escena creada: %d carriles x %d tramos, %d coches (%d clases)"),
				NumLanes, NumSegments, Spawned, Classes.Num());
		}

		// ---------------- Fases ----------------

		void StartPhase(UWorld* W, int32 Index)
		{
			PhaseIndex = Index;
			FPhaseResult& R = Results.AddDefaulted_GetRef();

			switch (Index)
			{
			case 0: R.Name = TEXT("BASELINE_NO_CARS"); SetLODCVars(0, 0); break;
			case 1: R.Name = TEXT("LOD_OFF");          SetLODCVars(0, 0); break;
			case 2: R.Name = TEXT("LOD_ON");           SetLODCVars(1, 0); break;
			case 3: R.Name = TEXT("FORCE_KINEMATIC"); SetLODCVars(1, 1); break;
			default: R.Name = TEXT("LOD_OFF_REPEAT");  SetLODCVars(0, 0); break; // descarta sesgo por orden
			}

			if (UTrafficVehicleRegistrySubsystem* Reg = UTrafficVehicleRegistrySubsystem::Get(W))
			{
				Reg->RequestLODUpdate();
			}

			for (FCarTrack& T : Tracks)
			{
				T = FCarTrack();
			}

			Stage = EStage::Warmup;
			PhaseStartSimTime = W->GetTimeSeconds();
			UE_LOG(LogTrafficBenchmark, Display, TEXT("Fase %s: calentamiento %.0fs, medicion %.0fs"), *R.Name, WarmupSec, DurationSec);
		}

		void SampleValidation(FPhaseResult& R, bool bFinal)
		{
			int32 Active = 0, Stuck = 0, Fallen = 0;

			for (const TWeakObjectPtr<ATrafficCar>& Weak : Cars)
			{
				ATrafficCar* Car = Weak.Get();
				if (!Car || !Car->IsPoolActive())
				{
					continue;
				}
				++Active;

				const float SpeedKmh = Car->GetForwardSpeedKmh();
				R.SpeedSumKmh += SpeedKmh;
				R.TargetSumKmh += Car->TargetSpeedKmh;
				++R.SpeedSamples;
				if (Car->IsKinematicLOD())
				{
					R.SpeedKinSum += SpeedKmh; R.TargetKinSum += Car->TargetSpeedKmh; ++R.KinSamples;
				}
				else
				{
					R.SpeedPhysSum += SpeedKmh; R.TargetPhysSum += Car->TargetSpeedKmh; ++R.PhysSamples;
				}

				const FVector Loc = Car->GetActorLocation();
				if (Loc.Z < -1000.f)
				{
					++Fallen;
				}
				if (SpeedKmh < 1.f)
				{
					++Stuck;
				}

				// Distancia temporal al lider (s), solo circulando.
				{
					const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
					if (!bFinal && D.bHasLeader && SpeedKmh > 5.f)
					{
						R.HeadwaySec.Add((D.LeaderGapCm / 100.f) / (SpeedKmh / 3.6f));
					}
				}

				// Desviacion lateral respecto al centro del carril actual (solo si no esta cambiando de carril).
				if (Car->SplineActor && Car->SplineActor->Spline && !Car->HasLaneActivity())
				{
					const FVector P = Car->SplineActor->Spline->FindLocationClosestToWorldLocation(Loc, ESplineCoordinateSpace::World);
					const float Err = FVector::Dist2D(P, Loc);

					if (Car->IsKinematicLOD())
					{
						R.LatErrKinSum += Err; ++R.LatErrKinSamples; R.LatErrKinMax = FMath::Max(R.LatErrKinMax, Err);
					}
					else
					{
						R.LatErrPhysSum += Err; ++R.LatErrPhysSamples; R.LatErrPhysMax = FMath::Max(R.LatErrPhysMax, Err);
					}
				}
			}

			if (bFinal)
			{
				R.ActiveAtEnd = Active;
				R.StuckAtEnd = Stuck;
				R.FallenAtEnd = Fallen;
			}
		}


		void UpdateBehavior(FPhaseResult& R, float DeltaTime)
		{
			if (DeltaTime <= KINDA_SMALL_NUMBER)
			{
				return;
			}
			R.MeasuredSec += DeltaTime;

			for (int32 i = 0; i < Cars.Num(); ++i)
			{
				ATrafficCar* Car = Cars[i].Get();
				if (!Car || !Car->IsPoolActive() || !Tracks.IsValidIndex(i))
				{
					continue;
				}
				FCarTrack& T = Tracks[i];
				++R.CarFrames;

				const float V = Car->GetForwardSpeedKmh() / 3.6f;
				if (T.bHasPrev)
				{
					const float A = (V - T.PrevSpeedMs) / DeltaTime;
					R.AccelAbsSum += FMath::Abs(A);
					++R.AccelSamples;
					if (A < -4.f)
					{
						++R.HardBrakeCarFrames;
						++R.HardBrakeByPath[T.PrevPedalPath & 7];
					}

					if (T.bHasPrevAccel)
					{
						R.JerkAbs.Add(FMath::Abs((A - T.PrevAccel) / DeltaTime));
					}
					T.PrevAccel = A;
					T.bHasPrevAccel = true;
				}
				T.PrevSpeedMs = V;

				const double NowSec = Car->GetWorld()->GetTimeSeconds();
				if (T.bHasPrev && T.PrevLaneState != ELaneChangeState::Changing && Car->LaneChangeState == ELaneChangeState::Changing)
				{
					++R.LaneChanges;
				}
				if (T.bHasPrev && T.PrevLaneState == ELaneChangeState::Changing && Car->LaneChangeState != ELaneChangeState::Changing)
				{
					T.LastLaneChangeEndSec = NowSec;
				}
				T.PrevLaneState = Car->LaneChangeState;
				T.bHasPrev = true;

				if (Car->GetDiagnostics().bEmergencyBrake) ++R.TTCBrakeCarFrames;
				if (Car->GetDiagnostics().BrakeOut > 0.45f) ++R.BrakeHighByPath[Car->GetDiagnostics().PedalPath & 7];
				T.PrevPedalPath = Car->GetDiagnostics().PedalPath;

				// Accidentes (el error lateral es caro: cada 10 frames por coche)
				if ((GFrameCounter + i) % 10 == 0)
				{
					const float Lat = LateralErrorCm(Car);
					if (IsCrashed(Car, Lat) && !R.Crashed.Contains(Car))
					{
						R.Crashed.Add(Car);
						LogCrash(R, Car, T, Lat, NowSec);
					}
					T.LastLatErrCm = Lat;
					T.MaxLatErrCm = FMath::Max(T.MaxLatErrCm, Lat);
				}
			}
		}

		void LogCrash(const FPhaseResult& R, const ATrafficCar* Car, const FCarTrack& T, float LatCm, double NowSec)
		{
			const FRotator Rot = Car->GetActorRotation();
			const TCHAR* Cause = (FMath::Abs(Rot.Roll) > 35.f || FMath::Abs(Rot.Pitch) > 35.f) ? TEXT("VUELCO") : TEXT("FUERA_DE_CARRIL");

			// Coche mas cercano (raro: solo al detectar un accidente)
			float NearestCm = BIG_NUMBER;
			FString NearestName = TEXT("none");
			for (const TWeakObjectPtr<ATrafficCar>& W : Cars)
			{
				const ATrafficCar* O = W.Get();
				if (O && O != Car && O->IsPoolActive())
				{
					const float D = FVector::Dist(O->GetActorLocation(), Car->GetActorLocation());
					if (D < NearestCm)
					{
						NearestCm = D;
						NearestName = O->GetName();
					}
				}
			}

			float Steer = 0.f, Throttle = 0.f, Brake = 0.f;
			if (UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(Car->GetVehicleMovementComponent()))
			{
				Steer = MC->GetSteeringInput();
				Throttle = MC->GetThrottleInput();
				Brake = MC->GetBrakeInput();
			}

			const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
			const float YawToLane = Car->SplineActor && Car->SplineActor->Spline
				? FMath::FindDeltaAngleDegrees(
					Car->SplineActor->Spline->FindRotationClosestToWorldLocation(Car->GetActorLocation(), ESplineCoordinateSpace::World).Yaw,
					Rot.Yaw)
				: 0.f;

			CrashCsv += FString::Printf(
				TEXT("%s,%.2f,%s,%s,%.0f,%.0f,%.0f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%.2f,%d,%.2f,%.2f,%.2f,%.0f,%s,%d,%.1f,%.2f,%s") LINE_TERMINATOR,
				*R.Name, NowSec - PhaseStartSimTime, *Car->GetName(), Cause,
				LatCm, T.LastLatErrCm, T.MaxLatErrCm,
				Rot.Roll, Rot.Pitch, YawToLane,
				Car->GetForwardSpeedKmh(), D.TargetKmh,
				(int32)Car->LaneChangeState, NowSec - T.LastLaneChangeEndSec,
				Car->IsKinematicLOD() ? 1 : 0,
				Steer, Throttle, Brake,
				NearestCm, *NearestName,
				D.bHasLeader ? 1 : 0, D.LeaderGapCm,
				Car->GetLastPhysicsResumeSec() >= 0.0 ? NowSec - Car->GetLastPhysicsResumeSec() : -1.0,
				Car->SplineActor ? *Car->SplineActor->GetName() : TEXT("none"));
		}

		void AnalyzeStuck(FPhaseResult& R)
		{
			TMap<const ATrafficCar*, FString> Reason;

			for (const TWeakObjectPtr<ATrafficCar>& Weak : Cars)
			{
				const ATrafficCar* Car = Weak.Get();
				if (Car && Car->IsPoolActive() && Car->GetForwardSpeedKmh() < 1.f)
				{
					Reason.Add(Car, ClassifyStopped(Car));
				}
			}

			for (const TPair<const ATrafficCar*, FString>& P : Reason)
			{
				R.StuckReasons.FindOrAdd(P.Value)++;

				// Raiz de la cola: seguir la cadena de lideres parados.
				FString Root = P.Value;
				if (P.Value == TEXT("COLA"))
				{
					TSet<const ATrafficCar*> Visited;
					const ATrafficCar* Cur = P.Key;
					Root = TEXT("COLA_SIN_RAIZ");
					while (Cur)
					{
						if (Visited.Contains(Cur))
						{
							Root = TEXT("CICLO");
							break;
						}
						Visited.Add(Cur);
						const FString* CurReason = Reason.Find(Cur);
						if (!CurReason)
						{
							Root = TEXT("LIDER_NO_PARADO");
							break;
						}
						if (*CurReason != TEXT("COLA"))
						{
							Root = *CurReason;
							break;
						}
						Cur = Cur->VehicleLeader;
					}
					if (Root == TEXT("CICLO")) ++R.QueueCycles;
				}
				R.QueueRoots.FindOrAdd(Root)++;

				const FTrafficCarDiagnostics& D = P.Key->GetDiagnostics();
				StuckCsv += FString::Printf(
					TEXT("%s,%s,%s,%s,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%.0f,%.1f,%.2f,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%d,%s") LINE_TERMINATOR,
					*R.Name, *P.Key->GetName(), *P.Value, *Root,
					D.TargetKmh, D.FreeKmh, D.FollowKmh, D.EndOfLaneKmh, D.CurvatureKmh, D.ObstacleKmh, D.IntersectionKmh, D.RoundaboutKmh,
					D.bHasLeader ? 1 : 0, D.LeaderGapCm, D.LeaderSpeedKmh, D.LeaderTTCSec,
					D.bEndStop ? 1 : 0, D.bEmergencyBrake ? 1 : 0, D.bMergeYieldBrake ? 1 : 0, D.bCooperatingAtMerge ? 1 : 0,
					D.bObstacleStopZone ? 1 : 0, D.bObstacleQueueWaiting ? 1 : 0, D.bCloseLeaderFullStop ? 1 : 0,
					D.bPostTransitionCap ? 1 : 0, D.bTickEarlyExit ? 1 : 0, P.Key->IsKinematicLOD() ? 1 : 0,
					(int32)P.Key->LaneChangeState,
					P.Key->SplineActor ? *P.Key->SplineActor->GetName() : TEXT("none"));
			}
		}

		static FString PathsToString(const int64 (&Counts)[8], double CarFrames)
		{
			static const TCHAR* Names[8] = { TEXT("salida"), TEXT("ttc"), TEXT("cede"), TEXT("coopera"), TEXT("normal"), TEXT("parada"), TEXT("6"), TEXT("7") };
			FString Out;
			for (int32 i = 0; i < 8; ++i)
			{
				if (Counts[i] > 0)
				{
					Out += FString::Printf(TEXT("%s%s=%.2f"), Out.IsEmpty() ? TEXT("") : TEXT(" "), Names[i], 100.0 * Counts[i] / CarFrames);
				}
			}
			return Out.IsEmpty() ? FString(TEXT("-")) : Out;
		}

		FString BehaviorSummary(const FPhaseResult& R) const
		{
			const double CarFrames = FMath::Max<int64>(1, R.CarFrames);
			const float CarMinutes = FMath::Max(0.001f, R.MeasuredSec / 60.f * FMath::Max(1, R.ActiveAtEnd));
			return FString::Printf(
				TEXT("%s,%d,%.3f,%.2f,%.3f,%.3f,%.2f,%.2f,%.2f,%d,%d,%d,\"%s\",\"%s\",\"%s\",\"%s\""),
				*R.Name, NumCars,
				R.AccelSamples ? R.AccelAbsSum / R.AccelSamples : 0.0,
				Percentile(R.JerkAbs, 0.95f),
				100.0 * R.HardBrakeCarFrames / CarFrames,
				100.0 * R.TTCBrakeCarFrames / CarFrames,
				Percentile(R.HeadwaySec, 0.1f), Percentile(R.HeadwaySec, 0.5f),
				R.LaneChanges / CarMinutes,
				R.Crashed.Num(), R.StuckAtEnd, R.QueueCycles,
				*MapToString(R.StuckReasons), *MapToString(R.QueueRoots),
				*PathsToString(R.HardBrakeByPath, CarFrames), *PathsToString(R.BrakeHighByPath, CarFrames));
		}

		static const TCHAR* BehaviorHeader()
		{
			return TEXT("phase,cars,accel_abs_avg_ms2,jerk_p95_ms3,hard_brake_pct,ttc_brake_pct,headway_p10_s,headway_p50_s,lane_changes_per_car_min,crashed,stuck_end,queue_cycles,stuck_reasons,queue_roots,hard_brake_pct_by_path,brake_gt045_pct_by_path");
		}

		FString PhaseSummary(const FPhaseResult& R) const
		{
			TArray<float> Ms;
			double Sum = 0.0;
			double KinSum = 0.0;
			for (const FFrameSample& F : R.Frames)
			{
				Ms.Add(F.FrameMs);
				Sum += F.FrameMs;
				KinSum += F.NumKinematic;
			}
			const int32 N = FMath::Max(1, R.Frames.Num());

			return FString::Printf(
				TEXT("%s,%d,%d,%.3f,%.3f,%.3f,%.3f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%d,%d,%d,%.1f,%.1f,%.1f,%.1f"),
				*R.Name, NumCars, R.Frames.Num(),
				Sum / N, Percentile(Ms, 0.5f), Percentile(Ms, 0.95f), Percentile(Ms, 0.99f),
				KinSum / N,
				R.SpeedSamples ? R.SpeedSumKmh / R.SpeedSamples : 0.0,
				R.SpeedSamples ? R.TargetSumKmh / R.SpeedSamples : 0.0,
				R.PhysSamples ? R.SpeedPhysSum / R.PhysSamples : 0.0,
				R.PhysSamples ? R.TargetPhysSum / R.PhysSamples : 0.0,
				R.KinSamples ? R.SpeedKinSum / R.KinSamples : 0.0,
				R.KinSamples ? R.TargetKinSum / R.KinSamples : 0.0,
				R.ActiveAtEnd, R.StuckAtEnd, R.FallenAtEnd,
				R.LatErrPhysSamples ? R.LatErrPhysSum / R.LatErrPhysSamples : 0.0, R.LatErrPhysMax,
				R.LatErrKinSamples ? R.LatErrKinSum / R.LatErrKinSamples : 0.0, R.LatErrKinMax);
		}

		static const TCHAR* SummaryHeader()
		{
			return TEXT("phase,cars,frames,avg_ms,p50_ms,p95_ms,p99_ms,avg_kinematic,avg_speed_kmh,avg_target_kmh,phys_speed_kmh,phys_target_kmh,kin_speed_kmh,kin_target_kmh,active_end,stuck_end,fallen_end,laterr_phys_avg_cm,laterr_phys_max_cm,laterr_kin_avg_cm,laterr_kin_max_cm");
		}

		void LogPhase(const FPhaseResult& R) const
		{
			UE_LOG(LogTrafficBenchmark, Display, TEXT("RESULT %s"), *PhaseSummary(R));
			if (R.ActiveAtEnd > 0)
			{
				UE_LOG(LogTrafficBenchmark, Display, TEXT("BEHAVIOR %s"), *BehaviorSummary(R));
			}
		}

		void Finish(UWorld* W)
		{
			Stage = EStage::Done;
			bFinished = true;

			const FString Dir = FPaths::ProjectSavedDir() / TEXT("TrafficBenchmark");
			const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));

			// Resumen (se acumula entre ejecuciones)
			const FString SummaryPath = Dir / TEXT("summary.csv");
			FString Summary;
			if (!FPaths::FileExists(SummaryPath))
			{
				Summary += FString(TEXT("timestamp,")) + SummaryHeader() + LINE_TERMINATOR;
			}
			for (const FPhaseResult& R : Results)
			{
				Summary += Stamp + TEXT(",") + PhaseSummary(R) + LINE_TERMINATOR;
			}
			FFileHelper::SaveStringToFile(Summary, *SummaryPath, FFileHelper::EEncodingOptions::AutoDetect,
				&IFileManager::Get(), FILEWRITE_Append);

			// Detalle por frame
			FString Frames = TEXT("phase,frame,frame_ms,num_kinematic") LINE_TERMINATOR;
			for (const FPhaseResult& R : Results)
			{
				for (int32 i = 0; i < R.Frames.Num(); ++i)
				{
					Frames += FString::Printf(TEXT("%s,%d,%.3f,%d") LINE_TERMINATOR, *R.Name, i, R.Frames[i].FrameMs, R.Frames[i].NumKinematic);
				}
			}
			const FString FramesPath = Dir / FString::Printf(TEXT("frames_%dcars_%s.csv"), NumCars, *Stamp);
			FFileHelper::SaveStringToFile(Frames, *FramesPath);

			// Comportamiento (se acumula) y detalle de coches parados
			const FString BehaviorPath = Dir / TEXT("behavior.csv");
			FString Behavior;
			if (!FPaths::FileExists(BehaviorPath))
			{
				Behavior += FString(TEXT("timestamp,")) + BehaviorHeader() + LINE_TERMINATOR;
			}
			for (const FPhaseResult& R : Results)
			{
				if (R.ActiveAtEnd > 0)
				{
					Behavior += Stamp + TEXT(",") + BehaviorSummary(R) + LINE_TERMINATOR;
				}
			}
			FFileHelper::SaveStringToFile(Behavior, *BehaviorPath, FFileHelper::EEncodingOptions::AutoDetect,
				&IFileManager::Get(), FILEWRITE_Append);

			const FString StuckPath = Dir / FString::Printf(TEXT("stuck_%dcars_%s.csv"), NumCars, *Stamp);
			FFileHelper::SaveStringToFile(
				FString(TEXT("phase,car,reason,queue_root,target_kmh,free_kmh,follow_kmh,end_kmh,curv_kmh,obst_kmh,inter_kmh,round_kmh,has_leader,leader_gap_cm,leader_kmh,ttc_s,end_stop,ttc_brake,merge_yield,coop_merge,obst_stopzone,obst_queue,close_leader_stop,post_transition_cap,tick_early_exit,kinematic,lane_change_state,lane") LINE_TERMINATOR) + StuckCsv,
				*StuckPath);

			const FString CrashPath = Dir / FString::Printf(TEXT("crashes_%dcars_%s.csv"), NumCars, *Stamp);
			FFileHelper::SaveStringToFile(
				FString(TEXT("phase,t_s,car,cause,lat_cm,prev_lat_cm,max_lat_cm,roll,pitch,yaw_to_lane,kmh,target_kmh,lane_change_state,s_since_lane_change,kinematic,steer,throttle,brake,nearest_cm,nearest_car,has_leader,leader_gap_cm,s_since_physics_resume,lane") LINE_TERMINATOR) + CrashCsv,
				*CrashPath);

			UE_LOG(LogTrafficBenchmark, Display, TEXT("Benchmark terminado. Resumen: %s  Comportamiento: %s  Parados: %s"), *SummaryPath, *BehaviorPath, *StuckPath);

			RestoreCVars();

			if (bQuit && GEngine)
			{
				GEngine->Exec(W, TEXT("quit"));
			}
		}
	};

	static TUniquePtr<FRunner> GRunner;
}

static FAutoConsoleCommandWithWorldAndArgs GTrafficBenchmarkCmd(
	TEXT("traffic.Benchmark"),
	TEXT("Genera una autovia de pruebas y mide el coste del trafico con/sin LOD. ")
	TEXT("Args: Cars=300 Warmup=8 Duration=20 Quit=0"),
	FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
	{
		using namespace TrafficBenchmark;

		if (!World || !World->IsGameWorld())
		{
			UE_LOG(LogTrafficBenchmark, Error, TEXT("traffic.Benchmark necesita un mundo de juego (PIE o -game)."));
			return;
		}

		if (GRunner && !GRunner->IsFinished())
		{
			UE_LOG(LogTrafficBenchmark, Warning, TEXT("Ya hay un benchmark en curso."));
			return;
		}

		int32 NumCars = 300;
		float Warmup = 8.f;
		float Duration = 20.f;
		bool bQuit = false;
		bool bProfile = false;
		GTrafficBenchNewPedals = false;
		bool bPlayOnly = false;

		for (const FString& Arg : Args)
		{
			FString Key, Value;
			if (Arg.Split(TEXT("="), &Key, &Value))
			{
				if (Key.Equals(TEXT("Cars"), ESearchCase::IgnoreCase))         NumCars = FMath::Clamp(FCString::Atoi(*Value), 1, 5000);
				else if (Key.Equals(TEXT("Warmup"), ESearchCase::IgnoreCase))  Warmup = FMath::Max(0.f, FCString::Atof(*Value));
				else if (Key.Equals(TEXT("Duration"), ESearchCase::IgnoreCase)) Duration = FMath::Max(1.f, FCString::Atof(*Value));
				else if (Key.Equals(TEXT("Quit"), ESearchCase::IgnoreCase))    bQuit = FCString::Atoi(*Value) != 0;
				else if (Key.Equals(TEXT("Profile"), ESearchCase::IgnoreCase)) bProfile = FCString::Atoi(*Value) != 0;
				else if (Key.Equals(TEXT("NewPedals"), ESearchCase::IgnoreCase)) GTrafficBenchNewPedals = FCString::Atoi(*Value) != 0;
				else if (Key.Equals(TEXT("Play"), ESearchCase::IgnoreCase))    bPlayOnly = FCString::Atoi(*Value) != 0;
			}
		}

		GRunner = MakeUnique<FRunner>(World, NumCars, Warmup, Duration, bQuit && !bPlayOnly, bProfile, bPlayOnly);
	}));

#endif // !UE_BUILD_SHIPPING

// Expuesto para otros diagnosticos (circuito).
FString TrafficClassifyStoppedCar(const ATrafficCar* Car)
{
	return Car ? TrafficBenchmark::ClassifyStopped(Car) : FString(TEXT("-"));
}
