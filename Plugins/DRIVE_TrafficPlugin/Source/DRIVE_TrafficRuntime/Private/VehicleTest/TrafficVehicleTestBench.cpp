#include "VehicleTest/TrafficVehicleTestBench.h"

#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "ChaosWheeledVehicleMovementComponent.h"
#include "ChaosVehicleWheel.h"
#include "ChaosVehicleManagerAsyncCallback.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "PhysicsEngine/PhysicsAsset.h"
#include "PhysicsEngine/BodyInstance.h"
#include "PhysicsEngine/SkeletalBodySetup.h"
#include "PhysicsEngine/AggregateGeom.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "UObject/ConstructorHelpers.h"
#include "Materials/MaterialInterface.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformMisc.h"
#include "DrawDebugHelpers.h"
#include "Objects/TrafficCar.h"

DEFINE_LOG_CATEGORY_STATIC(LogVehicleTest, Log, All);

namespace
{
	constexpr float GCms2 = 981.f;            // 1 g en cm/s^2
	constexpr float SkidRadiusCm = 4000.f;    // ISO 4138: R = 40 m
	constexpr float RunUpHoldSec = 2.0f;
	constexpr float FishhookAngleDeg = 10.f;  // angulo de rueda (~6,5 x el de 0,3 g a 80 km/h)
	constexpr float FishhookRateDps = 45.f;   // 720 grados/s de volante con desmultiplicacion ~16
	constexpr float FishhookDwellSec = 0.25f;

	const TCHAR* DefaultLeon = TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_SeatLeon.BP_TrafficCar_SeatLeon_C");

	// Regresion lineal simple (pendiente y/x).
	struct FLinFit
	{
		double N = 0, Sx = 0, Sy = 0, Sxx = 0, Sxy = 0;
		void Add(double X, double Y) { N += 1; Sx += X; Sy += Y; Sxx += X * X; Sxy += X * Y; }
		double Slope() const
		{
			const double D = N * Sxx - Sx * Sx;
			return (N >= 5 && FMath::Abs(D) > 1e-9) ? (N * Sxy - Sx * Sy) / D : 0.0;
		}
	};

	// Valor de pedal/volante "crudo" que hay que pedir para que Chaos aplique Desired tras su curva de entrada.
	float InvertInputCurve(const FVehicleInputRateConfig& Cfg, float Desired)
	{
		const float D = FMath::Clamp(Desired, -1.f, 1.f);
		FVehicleInputRateConfig& C = const_cast<FVehicleInputRateConfig&>(Cfg);
		if (C.InputCurveFunction == EInputFunctionType::LinearFunction)
		{
			return D;
		}
		if (C.InputCurveFunction == EInputFunctionType::SquaredFunction)
		{
			return FMath::Sign(D) * FMath::Sqrt(FMath::Abs(D));
		}
		float Lo = 0.f, Hi = 1.f;
		for (int32 It = 0; It < 24; ++It)
		{
			const float Mid = 0.5f * (Lo + Hi);
			(C.CalcControlFunction(Mid) < FMath::Abs(D) ? Lo : Hi) = Mid;
		}
		return FMath::Sign(D) * 0.5f * (Lo + Hi);
	}

	const TCHAR* CurveName(const FVehicleInputRateConfig& Cfg)
	{
		switch (Cfg.InputCurveFunction)
		{
		case EInputFunctionType::SquaredFunction: return TEXT("cuadratica");
		case EInputFunctionType::CustomCurve: return TEXT("curva propia");
		default: return TEXT("lineal");
		}
	}

	float Smooth(float Prev, float Raw, float Dt, float Tau)
	{
		const float A = 1.f - FMath::Exp(-Dt / FMath::Max(Tau, 1e-3f));
		return Prev + (Raw - Prev) * A;
	}
}

ATrafficVehicleTestBench::ATrafficVehicleTestBench()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));

	Pad = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Explanada"));
	Pad->SetupAttachment(RootComponent);
	Pad->SetMobility(EComponentMobility::Movable);
	Pad->SetCollisionProfileName(TEXT("BlockAll"));
	static ConstructorHelpers::FObjectFinder<UStaticMesh> CubeMesh(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (CubeMesh.Succeeded())
	{
		Pad->SetStaticMesh(CubeMesh.Object);
	}
	static ConstructorHelpers::FObjectFinder<UMaterialInterface> GridMat(TEXT("/Engine/EngineMaterials/WorldGridMaterial.WorldGridMaterial"));
	if (GridMat.Succeeded())
	{
		Pad->SetMaterial(0, GridMat.Object);
	}

	Camera = CreateDefaultSubobject<UCameraComponent>(TEXT("Camara"));
	Camera->SetupAttachment(RootComponent);
	Camera->SetUsingAbsoluteLocation(true);
	Camera->SetUsingAbsoluteRotation(true);
	Camera->SetFieldOfView(75.f);
}

// ============================================================================
// Secuencia
// ============================================================================

void ATrafficVehicleTestBench::BeginPlay()
{
	Super::BeginPlay();

	// Explanada: cubo de 1 m escalado; la cara superior queda a la Z del actor.
	Pad->SetRelativeLocation(FVector(0.f, 0.f, -50.f));
	Pad->SetRelativeScale3D(FVector(PadSizeCm / 100.f, PadSizeCm / 100.f, 1.f));
	PadTopZ = GetActorLocation().Z;

	const TCHAR* Cmd = FCommandLine::Get();
	FString S;
	if (FParse::Value(Cmd, TEXT("VTClasses="), S, false))
	{
		S.TrimQuotesInline();
		TArray<FString> Items;
		S.ParseIntoArray(Items, TEXT(","));
		VehicleClasses.Reset();
		for (const FString& It : Items)
		{
			VehicleClasses.Add(TSoftClassPtr<APawn>(FSoftObjectPath(It.TrimStartAndEnd())));
		}
	}
	if (FParse::Value(Cmd, TEXT("VTConfigs="), S, false))
	{
		S.TrimQuotesInline();
		S.ParseIntoArray(Configs, TEXT(","));
	}
	if (FParse::Value(Cmd, TEXT("VTTests="), S, false))
	{
		S.TrimQuotesInline();
		S.ParseIntoArray(Tests, TEXT(","));
	}
	if (FParse::Value(Cmd, TEXT("VTSpec="), S, false))
	{
		S.TrimQuotesInline();
		TArray<FString> Lines;
		if (FFileHelper::LoadFileToStringArray(Lines, *S))
		{
			for (FString L : Lines)
			{
				L.TrimStartAndEndInline();
				FString K, V;
				if (!L.IsEmpty() && !L.StartsWith(TEXT("#")) && L.Split(TEXT("="), &K, &V))
				{
					SpecValues.Add(K.TrimStartAndEnd(), V.TrimStartAndEnd());
				}
			}
			UE_LOG(LogVehicleTest, Display, TEXT("VTEST ficha tecnica %s: %d valores"), *S, SpecValues.Num());
		}
		else
		{
			UE_LOG(LogVehicleTest, Error, TEXT("VTEST no se puede leer la ficha tecnica %s"), *S);
		}
	}
	FParse::Value(Cmd, TEXT("VTMu="), TargetMu);
	FParse::Value(Cmd, TEXT("VTCoMHeight="), TargetCoMHeightCm);
	FParse::Value(Cmd, TEXT("VTClearance="), ChassisClearanceCm);
	if (FParse::Param(Cmd, TEXT("VTQuit")))
	{
		bQuitWhenDone = true;
	}

	if (VehicleClasses.Num() == 0)
	{
		VehicleClasses.Add(TSoftClassPtr<APawn>(FSoftObjectPath(DefaultLeon)));
	}
	if (Configs.Num() == 0)
	{
		Configs = { TEXT("Asset"), TEXT("Realista"), TEXT("RealistaCdM") };
	}
	if (Tests.Num() == 0)
	{
		Tests = { TEXT("acel"), TEXT("frenada"), TEXT("radio"), TEXT("escalon"),
			TEXT("anzuelo56"), TEXT("anzuelo64"), TEXT("anzuelo72"), TEXT("anzuelo80"), TEXT("iso3888") };
	}

	OutDir = FPaths::ProjectSavedDir() / TEXT("VehicleTest") / FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
	IFileManager::Get().MakeDirectory(*OutDir, true);
	SummaryCsv = OutDir / TEXT("resumen.csv");
	FFileHelper::SaveStringToFile(TEXT("Clase,Config,Prueba,Param,Metrica,Valor,Unidad\n"), *SummaryCsv,
		FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

	BuildQueue();
	UE_LOG(LogVehicleTest, Display, TEXT("VTEST_INICIO %d pruebas -> %s"), Queue.Num(), *OutDir);
	StartNextRun();
}

void ATrafficVehicleTestBench::BuildQueue()
{
	Queue.Reset();
	for (const TSoftClassPtr<APawn>& C : VehicleClasses)
	{
		FString ClassName = C.ToSoftObjectPath().GetAssetName();
		ClassName.RemoveFromEnd(TEXT("_C"));
		ClassName.RemoveFromStart(TEXT("BP_TrafficCar_"));
		for (FString Config : Configs)
		{
			Config.TrimStartAndEndInline();
			for (FString T : Tests)
			{
				T = T.TrimStartAndEnd().ToLower();
				FRun R;
				R.Class = C;
				R.ClassName = ClassName;
				R.Config = Config;
				if (T.StartsWith(TEXT("anzuelo")))
				{
					R.Test = TEXT("anzuelo");
					R.Param = FCString::Atof(*T.RightChop(7));
					if (R.Param <= 0.f) { R.Param = 64.f; }
				}
				else if (T.StartsWith(TEXT("iso3888")))
				{
					R.Test = TEXT("iso3888");
					R.Param = T.Len() > 7 ? FCString::Atof(*T.RightChop(7)) : 80.f;
					if (R.Param <= 0.f) { R.Param = 80.f; }
				}
				else
				{
					R.Test = T;
					R.Param = (T == TEXT("escalon")) ? 80.f : (T == TEXT("radio") ? SkidRadiusCm / 100.f : 100.f);
				}
				Queue.Add(R);
			}
		}
	}
}

void ATrafficVehicleTestBench::StartNextRun()
{
	if (Vehicle)
	{
		Vehicle->Destroy();
		Vehicle = nullptr;
		Move = nullptr;
	}

	++RunIndex;
	if (RunIndex >= Queue.Num())
	{
		FinishAll();
		return;
	}

	const FRun& R = Queue[RunIndex];
	Samples.Reset();
	PendingMetrics.Reset();
	Path = FPath();
	Phase = EPhase::Settle;
	PhaseTime = RunTime = StepTime = 0.f;
	Step = 0;
	bConfigApplied = false;
	PrevVCms = 0.f;
	PrevVel = FVector::ZeroVector;
	AxFiltG = AyFiltG = 0.f;
	LastThr = LastBrk = LastSteer = 0.f;
	LastPathErr = 0.f;
	Peak1 = Peak2 = Peak3 = Acc1 = 0.f;
	Count1 = Count2 = 0;
	for (int32 Ax = 0; Ax < 2; ++Ax) { BrakeAxleTorque[Ax] = BrakeAxleSkid[Ax] = BrakeAxleN[Ax] = 0.f; }
	bFlag1 = bFlag2 = false;
	OffPathTime = 0.f;
	MaxVSeenKmh = 0.f;
	SpeedInt = 0.f;
	SteerRatio = 1.f;
	PeakWheelAngle = 0.f;

	const FVector2D C2(PadCenter.X, PadCenter.Y);
	float Yaw = 0.f;
	if (R.Test == TEXT("radio"))
	{
		SkidCenter = C2;
		Start2D = SkidCenter + FVector2D(0.f, -SkidRadiusCm);   // centro a la derecha: giro a derechas
	}
	else
	{
		Start2D = C2 + FVector2D(-0.45f * PadSizeCm, 0.f);
	}

	// Trayectoria de referencia.
	if (R.Test == TEXT("iso3888"))
	{
		// Recta de lanzamiento de 400 m y despues el doble cambio de carril hacia la izquierda (-Y).
		const float X0 = 40000.f;
		const float Off = -350.f;
		for (float X = 0.f; X <= X0 + 12500.f + 30000.f; X += 50.f)
		{
			const float U = X - X0;
			float Y = 0.f;
			if (U > 1500.f && U < 4500.f)       { Y = Off * 0.5f * (1.f - FMath::Cos(PI * (U - 1500.f) / 3000.f)); }
			else if (U >= 4500.f && U <= 7000.f) { Y = Off; }
			else if (U > 7000.f && U < 9500.f)  { Y = Off * 0.5f * (1.f + FMath::Cos(PI * (U - 7000.f) / 2500.f)); }
			Path.P.Add(Start2D + FVector2D(X, Y));
		}
	}
	else if (R.Test == TEXT("radio"))
	{
		const int32 N = 720;
		for (int32 i = 0; i < N; ++i)
		{
			const float A = -HALF_PI + TWO_PI * i / N;   // empieza en Start2D y avanza en sentido creciente
			Path.P.Add(SkidCenter + SkidRadiusCm * FVector2D(FMath::Cos(A), FMath::Sin(A)));
		}
		Path.bClosed = true;
	}
	else
	{
		for (float X = 0.f; X <= 0.9f * PadSizeCm; X += 100.f)
		{
			Path.P.Add(Start2D + FVector2D(X, 0.f));
		}
	}

	if (UWorld* W = GetWorld())
	{
		FlushPersistentDebugLines(W);
		const float Z = PadTopZ + 3.f;
		const int32 Stride = Path.bClosed ? 4 : 10;
		for (int32 i = 0; i + Stride < Path.P.Num(); i += Stride)
		{
			DrawDebugLine(W, FVector(Path.P[i], Z), FVector(Path.P[i + Stride], Z), FColor(40, 200, 60), true, -1.f, 0, 8.f);
		}
		if (Path.bClosed)
		{
			DrawDebugLine(W, FVector(Path.P.Last(), Z), FVector(Path.P[0], Z), FColor(40, 200, 60), true, -1.f, 0, 8.f);
		}
	}

	if (!SpawnVehicle(Start2D, Yaw))
	{
		Metric(TEXT("Resultado"), 0, TEXT("no se pudo crear el vehiculo"));
		FinishRun(TEXT("error"));
		return;
	}
	UE_LOG(LogVehicleTest, Display, TEXT("VTEST_EMPIEZA [%d/%d] %s %s %s %.0f"),
		RunIndex + 1, Queue.Num(), *R.ClassName, *R.Config, *R.Test, R.Param);
}

void ATrafficVehicleTestBench::FinishRun(const FString& Outcome)
{
	const FRun& R = Queue[RunIndex];
	Metric(TEXT("Resultado"), 1, Outcome);
	FString Lines;
	for (const FString& L : PendingMetrics)
	{
		Lines += L + TEXT("\n");
	}
	FFileHelper::SaveStringToFile(Lines, *SummaryCsv, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM,
		&IFileManager::Get(), FILEWRITE_Append);
	WriteSeries();
	UE_LOG(LogVehicleTest, Display, TEXT("VTEST_TERMINA %s %s %s -> %s"), *R.ClassName, *R.Config, *R.Test, *Outcome);
	Phase = EPhase::Done;
	StartNextRun();
}

void ATrafficVehicleTestBench::FinishAll()
{
	Phase = EPhase::Idle;
	UE_LOG(LogVehicleTest, Display, TEXT("VTEST_FIN %s"), *SummaryCsv);
	if (GEngine)
	{
		GEngine->AddOnScreenDebugMessage(1, 30.f, FColor::Green, FString::Printf(TEXT("Pruebas terminadas: %s"), *SummaryCsv));
	}
	if (bQuitWhenDone)
	{
		FPlatformMisc::RequestExit(false, TEXT("VehicleTest"));
	}
}

// ============================================================================
// Vehiculo
// ============================================================================

bool ATrafficVehicleTestBench::SpawnVehicle(const FVector2D& Pos2D, float YawDeg)
{
	UWorld* W = GetWorld();
	UClass* Cls = Queue[RunIndex].Class.LoadSynchronous();
	if (!W || !Cls)
	{
		UE_LOG(LogVehicleTest, Error, TEXT("VTEST no se encuentra la clase %s"), *Queue[RunIndex].Class.ToString());
		return false;
	}

	const FTransform T(FRotator(0.f, YawDeg, 0.f), FVector(Pos2D, PadTopZ + 60.f));
	APawn* P = W->SpawnActorDeferred<APawn>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!P)
	{
		return false;
	}
	const FString& Config = Queue[RunIndex].Config;
	if (ATrafficCar* TC = Cast<ATrafficCar>(P))
	{
		// Se crea "en el pool" (sin IA) y se activa a mano: el Tick del coche no conduce.
		TC->bUsePooling = true;
		TC->bAutoActivateOnBeginPlay = false;
		TC->bNeverUseKinematicLOD = true;
		// Perfil de fisica de produccion (FTrafficPhysicsTuning) solo en las configuraciones "Perfil".
		// Con "Chasis" se aplica despues de sustituir el cuerpo fisico (recrearlo borraria los ajustes).
		TC->PhysicsTuning.bEnabled = Config.Contains(TEXT("Perfil")) && !Config.StartsWith(TEXT("Chasis"));
		int32 Pos = Config.Find(TEXT("_R"), ESearchCase::CaseSensitive);
		if (Pos != INDEX_NONE) { TC->PhysicsTuning.RearTireMu = FCString::Atof(*Config.Mid(Pos + 2)); }
		Pos = Config.Find(TEXT("_F"), ESearchCase::CaseSensitive);
		if (Pos != INDEX_NONE) { TC->PhysicsTuning.FrontTireMu = FCString::Atof(*Config.Mid(Pos + 2)); }
	}
	P->FinishSpawning(T);

	Vehicle = P;
	Move = P->FindComponentByClass<UChaosWheeledVehicleMovementComponent>();
	if (!Move)
	{
		UE_LOG(LogVehicleTest, Error, TEXT("VTEST %s no tiene ChaosWheeledVehicleMovementComponent"), *Cls->GetName());
		return false;
	}
	ActivateWithoutAI();
	{
		FString ClassName = Cls->GetName();
		ClassName.RemoveFromEnd(TEXT("_C"));
		ClassName.RemoveFromStart(TEXT("BP_TrafficCar_"));
		if (ApplySpecOverride(ClassName))
		{
			if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
			{
				if (TC->PhysicsTuning.bEnabled)
				{
					TC->ApplyPhysicsTuning(true);
				}
			}
		}
	}
	if (Config.StartsWith(TEXT("Chasis")))
	{
		ApplyChassisOverride();
		if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
		{
			if (Config.Contains(TEXT("Perfil")))
			{
				TC->PhysicsTuning.bEnabled = true;
				TC->ApplyPhysicsTuning(true);
			}
		}
	}
	if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
	{
		if (TC->IsPhysicsTuningApplied())
		{
			const FTrafficPhysicsTuning& PT = TC->PhysicsTuning;
			Metric(TEXT("Perfil"), 1, FString::Printf(TEXT("mu del. %.2f tras. %.2f; ABS %d; frenos %.0f/%.0f Nm; cambio instantaneo %d; CdM %.0f cm"),
				PT.FrontTireMu, PT.RearTireMu, PT.bABS ? 1 : 0, PT.FrontBrakeTorqueNm, PT.RearBrakeTorqueNm, PT.bInstantGearChange ? 1 : 0,
				TC->IsHeavyVehicle() ? PT.HeavyVehicleCenterOfMassHeightCm : PT.CenterOfMassHeightCm));
		}
	}
	return true;
}

bool ATrafficVehicleTestBench::ApplySpecOverride(const FString& ClassName)
{
	if (SpecValues.Num() == 0 || !Move)
	{
		return false;
	}
	auto Get = [&](const TCHAR* Key, FString& Out) -> bool
	{
		const FString* V = SpecValues.Find(ClassName + TEXT(".") + Key);
		if (V) { Out = *V; }
		return V != nullptr;
	};
	auto GetF = [&](const TCHAR* Key, float& Out) -> bool
	{
		FString V;
		if (!Get(Key, V)) { return false; }
		Out = FCString::Atof(*V);
		return true;
	};
	FString Applied, V;
	float F = 0.f;
	if (GetF(TEXT("Mass"), F)) { Move->Mass = F; Applied += FString::Printf(TEXT("masa %.0f; "), F); }
	if (GetF(TEXT("MaxTorque"), F)) { Move->EngineSetup.MaxTorque = F; Applied += FString::Printf(TEXT("par %.0f; "), F); }
	if (GetF(TEXT("MaxRPM"), F)) { Move->EngineSetup.MaxRPM = F; Applied += FString::Printf(TEXT("rpm max %.0f; "), F); }
	if (GetF(TEXT("IdleRPM"), F)) { Move->EngineSetup.EngineIdleRPM = F; }
	if (GetF(TEXT("EngineBrake"), F)) { Move->EngineSetup.EngineBrakeEffect = F; }
	if (GetF(TEXT("RevUpMOI"), F)) { Move->EngineSetup.EngineRevUpMOI = F; }
	if (Get(TEXT("TorqueCurve"), V))
	{
		// "rpm:Nm,rpm:Nm,..." (Chaos la normaliza por su maximo y la escala por MaxTorque). Sin curva externa: si el BP
		// apunta a un asset de curva compartido, GetRichCurve() devolveria ese asset y se cambiaria para todos los coches.
		Move->EngineSetup.TorqueCurve.ExternalCurve = nullptr;
		FRichCurve* RC = Move->EngineSetup.TorqueCurve.GetRichCurve();
		RC->Reset();
		TArray<FString> Pts;
		V.ParseIntoArray(Pts, TEXT(","));
		for (const FString& P : Pts)
		{
			FString A, B;
			if (P.Split(TEXT(":"), &A, &B))
			{
				RC->AddKey(FCString::Atof(*A), FCString::Atof(*B));
			}
		}
		Applied += FString::Printf(TEXT("curva %d puntos; "), RC->GetNumKeys());
	}
	if (Get(TEXT("Gears"), V))
	{
		TArray<FString> G;
		V.ParseIntoArray(G, TEXT(","));
		Move->TransmissionSetup.ForwardGearRatios.Reset();
		for (const FString& X : G) { Move->TransmissionSetup.ForwardGearRatios.Add(FCString::Atof(*X)); }
		Applied += FString::Printf(TEXT("%d marchas; "), G.Num());
	}
	if (GetF(TEXT("Final"), F)) { Move->TransmissionSetup.FinalRatio = F; }
	if (GetF(TEXT("TransmissionEfficiency"), F)) { Move->TransmissionSetup.TransmissionEfficiency = F; }
	if (Get(TEXT("Drive"), V))
	{
		Move->DifferentialSetup.DifferentialType = V == TEXT("FWD") ? EVehicleDifferential::FrontWheelDrive
			: (V == TEXT("AWD") ? EVehicleDifferential::AllWheelDrive : EVehicleDifferential::RearWheelDrive);
		Applied += V + TEXT("; ");
	}
	if (GetF(TEXT("RearSplit"), F)) { Move->DifferentialSetup.FrontRearSplit = F; }
	if (GetF(TEXT("Drag"), F)) { Move->DragCoefficient = F; }
	if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
	{
		FTrafficPhysicsTuning& PT = TC->PhysicsTuning;
		if (GetF(TEXT("CoMHeight"), F)) { PT.CenterOfMassHeightCm = F; PT.HeavyVehicleCenterOfMassHeightCm = F; Applied += FString::Printf(TEXT("CdM %.0f; "), F); }
		if (GetF(TEXT("MuFront"), F)) { PT.FrontTireMu = F; }
		if (GetF(TEXT("FrontLoad"), F)) { PT.FrontAxleLoadFraction = F; Applied += FString::Printf(TEXT("delante %.0f%%; "), F * 100.f); }
		if (GetF(TEXT("MuRear"), F)) { PT.RearTireMu = F; }
		if (GetF(TEXT("BrakeFront"), F)) { PT.FrontBrakeTorqueNm = F; }
		if (GetF(TEXT("BrakeRear"), F)) { PT.RearBrakeTorqueNm = F; }
		if (GetF(TEXT("BrakingMu"), F)) { PT.BrakingTireMu = F; Applied += FString::Printf(TEXT("mu frenada %.2f; "), F); }
		if (GetF(TEXT("UpLight"), F)) { PT.UpshiftLightRpmFraction = F; }
		if (GetF(TEXT("UpFull"), F)) { PT.UpshiftFullRpmFraction = F; }
		if (GetF(TEXT("DownLight"), F)) { PT.DownshiftLightRpmFraction = F; }
		if (GetF(TEXT("DownFull"), F)) { PT.DownshiftFullRpmFraction = F; }
	}
	if (Applied.IsEmpty())
	{
		return false;
	}
	// Chaos copia motor, caja, diferencial y masa al crear el vehiculo fisico.
	Move->RecreatePhysicsState();
	Metric(TEXT("FichaTecnica"), 1, Applied.TrimEnd());
	return true;
}

void ATrafficVehicleTestBench::ActivateWithoutAI()
{
	if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
	{
		TC->SetActorTickEnabled(false);
	}
	Vehicle->SetActorHiddenInGame(false);
	Vehicle->SetActorEnableCollision(true);
	if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
	{
		Prim->SetPhysicsLinearVelocity(FVector::ZeroVector);
		Prim->SetPhysicsAngularVelocityInDegrees(FVector::ZeroVector);
		Prim->WakeAllRigidBodies();
	}
	// Sin controlador Chaos ignora los pedales (bRequiresControllerForInputs): el banco conduce directamente.
	Move->SetRequiresControllerForInputs(false);
	Move->Activate();
	Move->SetComponentTickEnabled(true);
	SetInputs(0.f, 0.f, 0.f);
}

void ATrafficVehicleTestBench::SetInputs(float Throttle, float Brake, float Steer)
{
	// Valores EFECTIVOS (lo que aplica Chaos); se pide el valor crudo que da ese efectivo tras la curva de entrada.
	LastThr = FMath::Clamp(Throttle, 0.f, 1.f);
	LastBrk = FMath::Clamp(Brake, 0.f, 1.f);
	LastSteer = FMath::Clamp(Steer, -1.f, 1.f);
	if (Move)
	{
		Move->SetThrottleInput(InvertInputCurve(Move->ThrottleInputRate, LastThr));
		Move->SetBrakeInput(InvertInputCurve(Move->BrakeInputRate, LastBrk));
		Move->SetSteeringInput(InvertInputCurve(Move->SteeringInputRate, LastSteer));
		// Asentamiento con freno de mano: con el freno normal y el coche parado Chaos engrana la marcha atras.
		Move->SetHandbrakeInput(Phase == EPhase::Settle);
	}
}

void ATrafficVehicleTestBench::MeasureStatic()
{
	UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent());
	USkeletalMeshComponent* Mesh = Vehicle->FindComponentByClass<USkeletalMeshComponent>();
	const FTransform VT = Vehicle->GetActorTransform();

	const float Mass = Prim ? Prim->GetMass() : 0.f;
	const float ComH = Prim ? Prim->GetCenterOfMass().Z - PadTopZ : 0.f;

	// Ruedas: posicion de los huesos (comprueba de paso el rig).
	int32 BonesFound = 0;
	float FrontX = 0.f, RearX = 0.f, FrontYL = 0.f, FrontYR = 0.f;
	int32 NF = 0, NR = 0;
	WheelIsLeft.SetNum(Move->WheelSetups.Num());
	WheelIsFront.SetNum(Move->WheelSetups.Num());
	for (int32 i = 0; i < Move->WheelSetups.Num(); ++i)
	{
		const FName Bone = Move->WheelSetups[i].BoneName;
		FVector Local = FVector::ZeroVector;
		if (Mesh && Mesh->GetBoneIndex(Bone) != INDEX_NONE)
		{
			++BonesFound;
			Local = VT.InverseTransformPosition(Mesh->GetBoneLocation(Bone));
		}
		WheelIsLeft[i] = Local.Y < 0.f;
		WheelIsFront[i] = Local.X > 0.f;
		if (Local.X > 0.f)
		{
			FrontX += Local.X; ++NF;
			if (Local.Y < 0.f) { FrontYL = Local.Y; } else { FrontYR = Local.Y; }
		}
		else
		{
			RearX += Local.X; ++NR;
		}
	}
	if (NF > 0 && NR > 0)
	{
		WheelbaseCm = FrontX / NF - RearX / NR;
	}
	if (FrontYR - FrontYL > 50.f)
	{
		TrackCm = FrontYR - FrontYL;
	}
	WidthCm = Move->ChassisWidth > 50.f ? Move->ChassisWidth : 180.f;
	FrontMaxSteerDeg = (Move->Wheels.Num() > 0 && Move->Wheels[0]) ? FMath::Max(Move->Wheels[0]->MaxSteerAngle, 1.f) : 35.f;

	// Rozamiento del suelo que ve Chaos (si no hay material fisico usa 1,0).
	SurfaceFriction = 1.f;
	FString MatName = TEXT("ninguno");
	if (Move->Wheels.Num() > 0)
	{
		const FWheelStatus& WS = Move->GetWheelState(0);
		if (WS.PhysMaterial.IsValid())
		{
			SurfaceFriction = WS.PhysMaterial->Friction;
			MatName = WS.PhysMaterial->GetName();
		}
	}

	// Diagnostico de apoyo: cuerpo fisico frente a la base de las ruedas.
	if (Mesh)
	{
		float MinZ = TNumericLimits<float>::Max(), MaxZ = -TNumericLimits<float>::Max();
		int32 NB = 0;
		for (FBodyInstance* BI : Mesh->Bodies)
		{
			if (BI && BI->IsValidBodyInstance())
			{
				const FBox B = BI->GetBodyBounds();
				MinZ = FMath::Min(MinZ, (float)B.Min.Z);
				MaxZ = FMath::Max(MaxZ, (float)B.Max.Z);
				++NB;
			}
		}
		Metric(TEXT("CuerposFisicos"), NB, Mesh->GetPhysicsAsset() ? Mesh->GetPhysicsAsset()->GetName() : TEXT("sin physics asset"));
		if (NB > 0)
		{
			Metric(TEXT("CuerpoFisico_BaseZ"), MinZ - PadTopZ, TEXT("cm sobre el suelo"));
			Metric(TEXT("CuerpoFisico_TechoZ"), MaxZ - PadTopZ, TEXT("cm sobre el suelo"));
		}
		int32 InContact = 0;
		for (int32 i = 0; i < Move->WheelSetups.Num() && i < Move->Wheels.Num(); ++i)
		{
			const FName Bone = Move->WheelSetups[i].BoneName;
			const float R = Move->Wheels[i] ? Move->Wheels[i]->WheelRadius : 0.f;
			if (Mesh->GetBoneIndex(Bone) != INDEX_NONE)
			{
				Metric(FString::Printf(TEXT("Rueda%d_BaseZ"), i), Mesh->GetBoneLocation(Bone).Z - R - PadTopZ,
					FString::Printf(TEXT("cm (centro - radio %.1f)"), R));
			}
			InContact += Move->GetWheelState(i).bInContact ? 1 : 0;
		}
		Metric(TEXT("RuedasEnContacto"), InContact, FString::Printf(TEXT("de %d"), Move->Wheels.Num()));
		Metric(TEXT("RaizMalla_Z"), Mesh->GetComponentLocation().Z - PadTopZ, TEXT("cm sobre el suelo"));
	}

	Metric(TEXT("Masa"), Mass, TEXT("kg"));
	{
		float SumLoad = 0.f;
		for (int32 i = 0; i < Move->Wheels.Num(); ++i)
		{
			const FWheelStatus& WS = Move->GetWheelState(i);
			SumLoad += WS.SpringForce;
			if (UChaosVehicleWheel* Wh = Move->Wheels[i])
			{
				Metric(FString::Printf(TEXT("Susp_%d"), i), WS.NormalizedSuspensionLength,
					FString::Printf(TEXT("long. normalizada (0 = tope arriba); carga %.0f N; WheelLoadRatio %.2f; muelle %.0f; precarga %.0f; recorrido +%.0f/-%.0f cm"),
						WS.SpringForce / 100.f, Wh->WheelLoadRatio, Wh->SpringRate, Wh->SpringPreload, Wh->SuspensionMaxRaise, Wh->SuspensionMaxDrop));
			}
		}
		Metric(TEXT("CargaAgarre_SobrePeso"), Mass > 1.f ? SumLoad / (Mass * GCms2) : 0.f, TEXT("suma de cargas de rueda que usa Chaos / peso (parado)"));
		float FrontLoad = 0.f;
		for (int32 i = 0; i < Move->Wheels.Num() && i < WheelIsFront.Num(); ++i)
		{
			if (WheelIsFront[i]) { FrontLoad += Move->GetWheelState(i).SpringForce; }
		}
		Metric(TEXT("Reparto_Delante"), SumLoad > 1.f ? FrontLoad / SumLoad : 0.f, TEXT("parte del peso en el eje delantero (fuerza de los muelles, parado)"));
		// Carga que usa el agarre con WheelLoadRatio = 0 (RestingForce de la configuracion de cada clase de rueda).
		float RestF = 0.f, RestAll = 0.f;
		for (int32 i = 0; i < Move->WheelSetups.Num() && i < WheelIsFront.Num(); ++i)
		{
			if (UChaosVehicleWheel* CDO = Move->WheelSetups[i].WheelClass ? Move->WheelSetups[i].WheelClass.GetDefaultObject() : nullptr)
			{
				// GetPhysicsSuspensionConfig() rellena la configuracion desde las propiedades (WheelLoadRatio vuelve al
				// del asset): se repone el del perfil de fisica para no falsear las pruebas.
				Chaos::FSimpleSuspensionConfig& Cfg = const_cast<Chaos::FSimpleSuspensionConfig&>(CDO->GetPhysicsSuspensionConfig());
				const ATrafficCar* TCar = Cast<ATrafficCar>(Vehicle);
				if (TCar && TCar->IsPhysicsTuningApplied() && TCar->PhysicsTuning.bStaticWheelLoadForGrip)
				{
					Cfg.WheelLoadRatio = 0.f;
				}
				const float R = Cfg.RestingForce;
				RestAll += R;
				if (WheelIsFront[i]) { RestF += R; }
			}
		}
		Metric(TEXT("Reparto_Agarre"), RestAll > 1.f ? RestF / RestAll : 0.f,
			FString::Printf(TEXT("parte de la carga de agarre en el eje delantero (RestingForce; suma/peso %.2f)"), Mass > 1.f ? RestAll / (Mass * GCms2) : 0.f));
	}
	Metric(TEXT("Motor_ParMax"), Move->EngineSetup.MaxTorque, TEXT("Nm"));
	Metric(TEXT("Motor_RPMMax"), Move->EngineSetup.MaxRPM, TEXT("rpm"));
	Metric(TEXT("Motor_RalentiRPM"), Move->EngineSetup.EngineIdleRPM, TEXT("rpm"));
	Metric(TEXT("Motor_FrenoMotor"), Move->EngineSetup.EngineBrakeEffect, TEXT(""));
	Metric(TEXT("Motor_InerciaSubida"), Move->EngineSetup.EngineRevUpMOI, TEXT("(EngineRevUpMOI)"));
	Metric(TEXT("Motor_RitmoBajada"), Move->EngineSetup.EngineRevDownRate, TEXT("(EngineRevDownRate)"));
	{
		// Curva de par tal como la usa Chaos (normalizada por su maximo y escalada por MaxTorque).
		FString Curve;
		const FRichCurve* RC = Move->EngineSetup.TorqueCurve.GetRichCurveConst();
		float MinV = 0.f, MaxV = 0.f;
		if (RC && RC->GetNumKeys() > 0)
		{
			RC->GetValueRange(MinV, MaxV);
			for (float Rpm = 1000.f; Rpm <= Move->EngineSetup.MaxRPM + 1.f; Rpm += 1000.f)
			{
				Curve += FString::Printf(TEXT("%.0f:%.0f "), Rpm, MaxV > 0.f ? RC->Eval(Rpm) / MaxV * Move->EngineSetup.MaxTorque : 0.f);
			}
		}
		Metric(TEXT("Motor_CurvaPar"), RC ? RC->GetNumKeys() : 0, Curve.IsEmpty() ? TEXT("sin curva") : *Curve.TrimEnd());
	}
	{
		static const TCHAR* DiffNames[] = { TEXT("indefinida"), TEXT("total"), TEXT("delantera"), TEXT("trasera") };
		const int32 DT = (int32)Move->DifferentialSetup.DifferentialType;
		Metric(TEXT("Traccion_Diferencial"), DT, DT >= 0 && DT < 4 ? DiffNames[DT] : TEXT("?"));
		Metric(TEXT("Traccion_RepartoTrasero"), Move->DifferentialSetup.FrontRearSplit, TEXT("(FrontRearSplit, solo total)"));
		FString Driven;
		for (int32 i = 0; i < Move->Wheels.Num(); ++i)
		{
			if (const UChaosVehicleWheel* Wh = Move->Wheels[i])
			{
				Driven += FString::Printf(TEXT("r%d[%s eje=%d motor=%d freno=%d mano=%d giro=%.0f radio=%.1f mu=%.2f rigidez=%.0f deslizLat=%.2f] "), i,
					Move->WheelSetups.IsValidIndex(i) ? *Move->WheelSetups[i].BoneName.ToString() : TEXT("?"),
					(int32)Wh->AxleType, Wh->bAffectedByEngine ? 1 : 0, Wh->bAffectedByBrake ? 1 : 0, Wh->bAffectedByHandbrake ? 1 : 0,
					Wh->MaxSteerAngle, Wh->WheelRadius, Wh->FrictionForceMultiplier, Wh->CorneringStiffness, Wh->SideSlipModifier);
			}
		}
		Metric(TEXT("Traccion_Ruedas"), Move->Wheels.Num(), Driven.TrimEnd());
	}
	Metric(TEXT("Aero_Cx"), Move->DragCoefficient, TEXT("(DragCoefficient)"));
	Metric(TEXT("Aero_Carga"), Move->DownforceCoefficient, TEXT("(DownforceCoefficient)"));
	{
		FString Gears;
		for (float G : Move->TransmissionSetup.ForwardGearRatios) { Gears += FString::Printf(TEXT("%.2f "), G); }
		Metric(TEXT("Caja_Marchas"), Move->TransmissionSetup.ForwardGearRatios.Num(), Gears.TrimEnd());
	}
	Metric(TEXT("Caja_GrupoFinal"), Move->TransmissionSetup.FinalRatio, TEXT(""));
	Metric(TEXT("Caja_CambioArribaRPM"), Move->TransmissionSetup.ChangeUpRPM, TEXT("rpm"));
	Metric(TEXT("Caja_CambioAbajoRPM"), Move->TransmissionSetup.ChangeDownRPM, TEXT("rpm"));
	Metric(TEXT("Caja_TiempoCambio"), Move->TransmissionSetup.GearChangeTime, TEXT("s (en punto muerto durante el cambio)"));
	Metric(TEXT("Caja_Eficiencia"), Move->TransmissionSetup.TransmissionEfficiency, TEXT(""));
	Metric(TEXT("Curva_Volante"), (float)Move->SteeringInputRate.InputCurveFunction, CurveName(Move->SteeringInputRate));
	Metric(TEXT("Curva_Acelerador"), (float)Move->ThrottleInputRate.InputCurveFunction, CurveName(Move->ThrottleInputRate));
	Metric(TEXT("Curva_Freno"), (float)Move->BrakeInputRate.InputCurveFunction, CurveName(Move->BrakeInputRate));
	Metric(TEXT("Ritmo_Freno"), Move->BrakeInputRate.RiseRate, FString::Printf(TEXT("subida/s (bajada %.1f/s)"), Move->BrakeInputRate.FallRate));
	Metric(TEXT("Ritmo_Acelerador"), Move->ThrottleInputRate.RiseRate, FString::Printf(TEXT("subida/s (bajada %.1f/s)"), Move->ThrottleInputRate.FallRate));
	Metric(TEXT("Direccion_FactorCalibrado"), SteerRatio, TEXT("angulo real / previsto (parado)"));
	for (int32 i = 0; i < Move->Wheels.Num(); ++i)
	{
		if (Move->Wheels[i])
		{
			Metric(FString::Printf(TEXT("Freno_ParMax_%d"), i), Move->Wheels[i]->MaxBrakeTorque, TEXT("Nm"));
		}
	}
	Metric(TEXT("AlturaCdM"), ComH, TEXT("cm"));
	Metric(TEXT("Batalla"), WheelbaseCm, TEXT("cm"));
	Metric(TEXT("Via"), TrackCm, TEXT("cm"));
	Metric(TEXT("SSF"), ComH > 1.f ? TrackCm / (2.f * ComH) : 0.f, TEXT("factor estabilidad estatica (g de vuelco)"));
	Metric(TEXT("HuesosRueda"), BonesFound, FString::Printf(TEXT("de %d"), Move->WheelSetups.Num()));
	Metric(TEXT("FriccionSuelo"), SurfaceFriction, MatName);
	Metric(TEXT("GiroMaxDel"), FrontMaxSteerDeg, TEXT("grados"));
	for (int32 i = 0; i < Move->Wheels.Num(); ++i)
	{
		if (UChaosVehicleWheel* Wh = Move->Wheels[i])
		{
			Metric(FString::Printf(TEXT("MuEfectiva_%d"), i), SurfaceFriction * Wh->FrictionForceMultiplier, TEXT("suelo x FrictionForceMultiplier"));
		}
	}
}

void ATrafficVehicleTestBench::ApplyConfig()
{
	const FString& Config = Queue[RunIndex].Config;
	if (Config.Contains(TEXT("Realista")))
	{
		// Cambio instantaneo: con GearChangeTime > 0 el motor se revoluciona en punto muerto por encima de
		// ChangeUpRPM y la caja automatica sube en cascada hasta la ultima marcha. Se recrea el vehiculo Chaos
		// para que tome la transmision; despues se aplican los ajustes por rueda.
		if (Move->TransmissionSetup.GearChangeTime > 0.f)
		{
			Metric(TEXT("Cfg_TiempoCambio"), 0.f, FString::Printf(TEXT("s (antes %.2f)"), Move->TransmissionSetup.GearChangeTime));
			Move->TransmissionSetup.GearChangeTime = 0.f;
			Move->RecreatePhysicsState();
			Move->SetRequiresControllerForInputs(false);
		}
		const float Mult = TargetMu / FMath::Max(SurfaceFriction, 0.05f);
		for (int32 i = 0; i < Move->Wheels.Num(); ++i)
		{
			Move->SetWheelFrictionMultiplier(i, Mult);
			Move->SetABSEnabled(i, true);
			Move->SetTractionControlEnabled(i, true);
			const bool bFront = WheelIsFront.IsValidIndex(i) ? WheelIsFront[i] : (i < 2);
			Move->SetWheelMaxBrakeTorque(i, bFront ? RealFrontBrakeTorque : RealRearBrakeTorque);
		}
		Metric(TEXT("Cfg_FrenoDelTras"), RealFrontBrakeTorque, FString::Printf(TEXT("Nm del. / %.0f Nm tras."), RealRearBrakeTorque));
		Metric(TEXT("Cfg_FrictionMultiplier"), Mult, FString::Printf(TEXT("mu objetivo %.2f"), TargetMu));
	}
	if (Config.Contains(TEXT("CdM")))
	{
		if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
		{
			const float ComH = Prim->GetCenterOfMass().Z - PadTopZ;
			FVector Nudge = FVector::ZeroVector;
			if (FBodyInstance* BI = Prim->GetBodyInstance())
			{
				Nudge = BI->COMNudge;
			}
			Nudge.Z += TargetCoMHeightCm - ComH;
			Prim->SetCenterOfMass(Nudge);
			Metric(TEXT("Cfg_DesplazamientoCdM"), TargetCoMHeightCm - ComH, TEXT("cm"));
		}
	}
	bConfigApplied = true;
}

void ATrafficVehicleTestBench::ApplyChassisOverride()
{
	// Sustituye (solo en esta instancia) el physics asset por uno con una unica caja de chasis en el hueso
	// raiz que empieza ChassisClearanceCm por encima de la base de las ruedas. No toca ningun asset.
	USkeletalMeshComponent* Mesh = Vehicle->FindComponentByClass<USkeletalMeshComponent>();
	USkeletalMesh* SK = Mesh ? Mesh->GetSkeletalMeshAsset() : nullptr;
	if (!SK)
	{
		return;
	}
	const FBoxSphereBounds MB = SK->GetBounds();
	float WheelBottom = TNumericLimits<float>::Max();
	for (int32 i = 0; i < Move->WheelSetups.Num() && i < Move->Wheels.Num(); ++i)
	{
		const FName Bone = Move->WheelSetups[i].BoneName;
		if (Mesh->GetBoneIndex(Bone) != INDEX_NONE && Move->Wheels[i])
		{
			const FVector P = Mesh->GetBoneLocation(Bone, EBoneSpaces::ComponentSpace);
			WheelBottom = FMath::Min(WheelBottom, (float)P.Z - Move->Wheels[i]->WheelRadius);
		}
	}
	if (WheelBottom == TNumericLimits<float>::Max())
	{
		WheelBottom = MB.Origin.Z - MB.BoxExtent.Z;
	}
	{
		float BodyMinZ = TNumericLimits<float>::Max();
		for (FBodyInstance* B : Mesh->Bodies)
		{
			if (B && B->IsValidBodyInstance())
			{
				const FBox Box = B->GetBodyBounds();
				for (int32 k = 0; k < 8; ++k)
				{
					const FVector Corner((k & 1) ? Box.Max.X : Box.Min.X, (k & 2) ? Box.Max.Y : Box.Min.Y, (k & 4) ? Box.Max.Z : Box.Min.Z);
					BodyMinZ = FMath::Min(BodyMinZ, (float)Mesh->GetComponentTransform().InverseTransformPosition(Corner).Z);
				}
			}
		}
		if (BodyMinZ >= WheelBottom + 5.f)
		{
			Metric(TEXT("Cfg_Chasis"), 0, FString::Printf(TEXT("no hace falta (cuerpo desde %.0f cm, ruedas apoyan a %.0f)"), BodyMinZ, WheelBottom));
			return;
		}
	}
	const float ZMin = WheelBottom + ChassisClearanceCm;
	const float ZMax = MB.Origin.Z + MB.BoxExtent.Z - 5.f;
	const float HalfX = FMath::Max(MB.BoxExtent.X - 10.f, 50.f);
	const float HalfY = FMath::Min(MB.BoxExtent.Y, WidthCm > 50.f ? 0.5f * WidthCm : 90.f);

	ChassisPA = NewObject<UPhysicsAsset>(this, TEXT("PA_ChasisBanco"), RF_Transient);
	USkeletalBodySetup* BS = NewObject<USkeletalBodySetup>(ChassisPA, NAME_None, RF_Transient);
	BS->BoneName = Mesh->GetBoneName(0);
	UPhysicsAsset* OrigPA = Mesh->GetPhysicsAsset();
	if (OrigPA && OrigPA->SkeletalBodySetups.Num() > 0 && OrigPA->SkeletalBodySetups[0])
	{
		BS->DefaultInstance.CopyBodyInstancePropertiesFrom(&OrigPA->SkeletalBodySetups[0]->DefaultInstance);
		BS->PhysMaterial = OrigPA->SkeletalBodySetups[0]->PhysMaterial;
	}
	FKBoxElem Box(2.f * HalfX, 2.f * HalfY, ZMax - ZMin);
	Box.Center = FVector(MB.Origin.X, 0.f, 0.5f * (ZMin + ZMax));
	BS->AggGeom.BoxElems.Add(Box);
	ChassisPA->SkeletalBodySetups.Add(BS);
	ChassisPA->UpdateBodySetupIndexMap();
	ChassisPA->UpdateBoundsBodiesArray();
	BS->CreatePhysicsMeshes();

	Mesh->SetPhysicsAsset(ChassisPA, true);
	Move->RecreatePhysicsState();
	Move->SetRequiresControllerForInputs(false);

	const FTransform RootT = Mesh->GetBoneTransform(0, FTransform::Identity);
	Metric(TEXT("Cfg_ChasisZMin"), ZMin, FString::Printf(TEXT("cm (base ruedas %.1f, hueso %s en z=%.1f)"),
		WheelBottom, *BS->BoneName.ToString(), RootT.GetLocation().Z));
	Metric(TEXT("Cfg_ChasisZMax"), ZMax, TEXT("cm"));
	Metric(TEXT("Cfg_ChasisLargoAncho"), 2.f * HalfX, FString::Printf(TEXT("cm de largo x %.0f de ancho"), 2.f * HalfY));
}

// ============================================================================
// Conduccion
// ============================================================================

float ATrafficVehicleTestBench::SteerForWheelAngleDeg(float WheelAngleDeg) const
{
	// Chaos reduce el giro con la velocidad (SteeringCurve, eje X en mph).
	float Scale = 1.f;
	if (Move)
	{
		if (const FRichCurve* Curve = Move->SteeringSetup.SteeringCurve.GetRichCurveConst())
		{
			if (Curve->GetNumKeys() > 0)
			{
				float MinV = 0.f, MaxV = 1.f;
				Curve->GetValueRange(MinV, MaxV);
				const float Mph = FMath::Abs(Move->GetForwardSpeed()) * 0.0223694f;
				Scale = MaxV > 1e-3f ? Curve->Eval(Mph) / MaxV : 1.f;
			}
		}
	}
	const float K = FrontMaxSteerDeg * FMath::Max(Scale, 0.05f) * SteerRatio;
	return FMath::Clamp(WheelAngleDeg / K, -1.f, 1.f);
}

float ATrafficVehicleTestBench::FollowPath(FPath& P, float LookAheadCm, float* OutLatErrCm)
{
	const int32 N = P.P.Num();
	if (N < 2 || !Vehicle)
	{
		return 0.f;
	}
	auto Wrap = [&](int32 i) { return P.bClosed ? ((i % N) + N) % N : FMath::Clamp(i, 0, N - 1); };

	const FVector Loc = Vehicle->GetActorLocation();
	const FVector2D Pos(Loc.X, Loc.Y);

	int32 Best = P.LastIdx;
	float BestD = TNumericLimits<float>::Max();
	for (int32 k = -5; k < 300; ++k)
	{
		const int32 i = P.LastIdx + k;
		if (!P.bClosed && (i < 0 || i >= N))
		{
			continue;
		}
		const float D = FVector2D::DistSquared(Pos, P.P[Wrap(i)]);
		if (D < BestD)
		{
			BestD = D;
			Best = Wrap(i);
		}
	}
	P.LastIdx = Best;

	const int32 Next = Wrap(Best + 1);
	FVector2D Seg = P.P[Next] - P.P[Best];
	Seg.Normalize();
	const FVector2D Rel = Pos - P.P[Best];
	const float LatErr = Seg.X * Rel.Y - Seg.Y * Rel.X;   // >0: el coche esta a la derecha de la trayectoria
	if (OutLatErrCm)
	{
		*OutLatErrCm = LatErr;
	}

	float Acc = 0.f;
	int32 i = Best;
	FVector2D Target = P.P[Best];
	for (int32 Guard = 0; Acc < LookAheadCm && Guard < N; ++Guard)
	{
		const int32 n = Wrap(i + 1);
		if (n == i)
		{
			break;
		}
		Acc += FVector2D::Distance(P.P[i], P.P[n]);
		i = n;
		Target = P.P[i];
	}

	// Persecucion pura (modelo bicicleta).
	const FVector D(Target.X - Loc.X, Target.Y - Loc.Y, 0.f);
	const float Lx = FVector::DotProduct(D, Vehicle->GetActorForwardVector());
	const float Ly = FVector::DotProduct(D, Vehicle->GetActorRightVector());
	const float Alpha = FMath::Atan2(Ly, Lx);
	const float Dist = FMath::Max(D.Size2D(), 100.f);
	const float DeltaDeg = FMath::RadiansToDegrees(FMath::Atan2(2.f * WheelbaseCm * FMath::Sin(Alpha), Dist));
	return SteerForWheelAngleDeg(DeltaDeg);
}

float ATrafficVehicleTestBench::SpeedControl(float TargetKmh, float& OutBrake)
{
	// PI sobre el acelerador efectivo (m/s); integra solo cerca del objetivo para no acumular en la aceleracion.
	const float Dt = GetWorld() ? GetWorld()->GetDeltaSeconds() : 0.016f;
	const float V = Move ? Move->GetForwardSpeed() / 100.f : 0.f;
	const float E = TargetKmh / 3.6f - V;
	OutBrake = 0.f;
	if (FMath::Abs(E) < 3.f)
	{
		SpeedInt = FMath::Clamp(SpeedInt + E * Dt, -20.f, 20.f);
	}
	if (E < -2.f)
	{
		OutBrake = FMath::Clamp(-0.08f * E, 0.f, 0.6f);
		return 0.f;
	}
	return FMath::Clamp(0.1f + 0.25f * E + 0.06f * SpeedInt, 0.f, 1.f);
}

// ============================================================================
// Tick
// ============================================================================

void ATrafficVehicleTestBench::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	if (APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
	{
		if (PC->GetViewTarget() != this)
		{
			PC->SetViewTarget(this);
		}
	}

	if (Phase == EPhase::Idle || Phase == EPhase::Done || !Vehicle || !Move || DeltaTime <= 0.f)
	{
		return;
	}
	UpdateChaseCamera(DeltaTime);
	PhaseTime += DeltaTime;
	// El coche no hace Tick en el banco: las marchas las elige aqui la misma logica que en el trafico.
	if (ATrafficCar* TC = Cast<ATrafficCar>(Vehicle))
	{
		TC->UpdateAIGearbox(DeltaTime);
		TC->UpdateBrakingGrip();
	}

	if (Phase == EPhase::Settle)
	{
		// Calibracion de la direccion parado: volante efectivo 0,25 entre 0,4 y 1,3 s y se mide el angulo real.
		const bool bProbe = PhaseTime >= 0.4f && PhaseTime < 1.3f;
		SetInputs(0.f, 0.f, bProbe ? 0.25f : 0.f);
		if (PhaseTime >= 1.25f && PhaseTime - DeltaTime < 1.25f && Move->PhysicsVehicleOutput()
			&& Move->Wheels.Num() >= 2 && Move->PhysicsVehicleOutput()->Wheels.Num() >= 2 && Move->Wheels[0] && Move->Wheels[1])
		{
			const float Real = 0.5f * (FMath::Abs(Move->Wheels[0]->GetSteerAngle()) + FMath::Abs(Move->Wheels[1]->GetSteerAngle()));
			const float MaxSteer = (Move->Wheels[0]->MaxSteerAngle > 1.f) ? Move->Wheels[0]->MaxSteerAngle : 35.f;
			FrontMaxSteerDeg = MaxSteer;
			SteerRatio = FMath::Clamp(Real / (MaxSteer * 0.25f), 0.2f, 1.5f);
			if (const FRichCurve* Curve = Move->SteeringSetup.SteeringCurve.GetRichCurveConst())
			{
				if (Curve->GetNumKeys() > 0)
				{
					float MinV = 0.f, MaxV = 1.f;
					Curve->GetValueRange(MinV, MaxV);
					const float S0 = MaxV > 1e-3f ? Curve->Eval(0.f) / MaxV : 1.f;
					SteerRatio = FMath::Clamp(Real / FMath::Max(MaxSteer * S0 * 0.25f, 0.01f), 0.2f, 1.5f);
				}
			}
		}
		if (!bConfigApplied && PhaseTime >= 1.5f)
		{
			MeasureStatic();
			ApplyConfig();
		}
		if (PhaseTime >= 2.5f)
		{
			if (Queue[RunIndex].Config.Contains(TEXT("CdM")))
			{
				if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
				{
					Metric(TEXT("AlturaCdM_Aplicada"), Prim->GetCenterOfMass().Z - PadTopZ, TEXT("cm"));
				}
			}
			Phase = EPhase::Run;
			PrevVCms = Move->GetForwardSpeed();
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
			{
				PrevVel = Prim->GetPhysicsLinearVelocity();
			}
		}
		return;
	}

	RunTime += DeltaTime;
	StepTime += DeltaTime;

	// Si no arranca (p.ej. ruedas sin contacto con el suelo) no tiene sentido esperar al tiempo limite.
	if (RunTime > 8.f && MaxVSeenKmh < 2.f)
	{
		int32 InContact = 0;
		for (int32 i = 0; i < Move->Wheels.Num(); ++i) { InContact += Move->GetWheelState(i).bInContact ? 1 : 0; }
		Metric(TEXT("RuedasEnContacto"), InContact, TEXT("tras 8 s a fondo"));
		FinishRun(TEXT("no se mueve"));
		return;
	}

	const FString& T = Queue[RunIndex].Test;
	bool bDone = true;
	if (T == TEXT("acel"))         { bDone = TickAcel(DeltaTime); }
	else if (T == TEXT("frenada")) { bDone = TickFrenada(DeltaTime); }
	else if (T == TEXT("radio"))   { bDone = TickRadio(DeltaTime); }
	else if (T == TEXT("escalon")) { bDone = TickEscalon(DeltaTime); }
	else if (T == TEXT("anzuelo")) { bDone = TickAnzuelo(DeltaTime); }
	else if (T == TEXT("iso3888")) { bDone = TickIso3888(DeltaTime); }
	else
	{
		FinishRun(TEXT("prueba desconocida"));
		return;
	}

	if (GEngine && Vehicle)
	{
		const FRun& R = Queue[RunIndex];
		const FSample* Last = Samples.Num() ? &Samples.Last() : nullptr;
		GEngine->AddOnScreenDebugMessage(1, 0.f, FColor::White, FString::Printf(
			TEXT("[%d/%d] %s | %s | %s %.0f   t=%.1f s   v=%.1f km/h   ay=%.2f g   ax=%.2f g   balanceo=%.1f   ruedas=%d"),
			RunIndex + 1, Queue.Num(), *R.ClassName, *R.Config, *R.Test, R.Param, RunTime,
			Last ? Last->VKmh : 0.f, Last ? Last->AyG : 0.f, Last ? Last->AxG : 0.f, Last ? Last->Roll : 0.f,
			Last ? FMath::CountBits(static_cast<uint64>(Last->ContactMask)) : 0));
	}
}

void ATrafficVehicleTestBench::Record(float PathErrCm)
{
	UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent());
	if (!Prim)
	{
		return;
	}
	const float Dt = FMath::Max(GetWorld()->GetDeltaSeconds(), 1e-4f);
	const FVector Vel = Prim->GetPhysicsLinearVelocity();
	const FVector W = Prim->GetPhysicsAngularVelocityInRadians();
	const FRotator Rot = Vehicle->GetActorRotation();
	const FVector Fwd = Vehicle->GetActorForwardVector();
	const FVector Right = Vehicle->GetActorRightVector();

	const float VFwd = FVector::DotProduct(Vel, Fwd);
	const float VH = Vel.Size2D();
	const FVector Acc = (Vel - PrevVel) / Dt;
	AxFiltG = Smooth(AxFiltG, FVector::DotProduct(Acc, Fwd) / GCms2, Dt, 0.08f);
	AyFiltG = Smooth(AyFiltG, VH * W.Z / GCms2, Dt, 0.05f);
	PrevVel = Vel;
	PrevVCms = VFwd;
	LastPathErr = PathErrCm;

	FSample S;
	S.T = RunTime;
	S.X = (Vehicle->GetActorLocation().X - PadCenter.X) / 100.f;
	S.Y = (Vehicle->GetActorLocation().Y - PadCenter.Y) / 100.f;
	S.VKmh = VFwd * 0.036f;
	S.AxG = AxFiltG;
	S.AyG = AyFiltG;
	S.YawRateDps = FMath::RadiansToDegrees(W.Z);
	S.Roll = Rot.Roll;
	S.Pitch = Rot.Pitch;
	S.SteerIn = LastSteer;
	S.SteerL = S.SteerR = 0.f;
	if (Move->PhysicsVehicleOutput())
	{
		for (int32 i = 0; i < Move->Wheels.Num() && i < 2; ++i)
		{
			if (Move->Wheels[i] && Move->PhysicsVehicleOutput()->Wheels.Num() > i)
			{
				(i == 0 ? S.SteerL : S.SteerR) = Move->Wheels[i]->GetSteerAngle();
			}
		}
	}
	PeakWheelAngle = FMath::Max(PeakWheelAngle, 0.5f * (FMath::Abs(S.SteerL) + FMath::Abs(S.SteerR)));
	S.Thr = LastThr;
	S.Brk = LastBrk;
	S.PathErr = PathErrCm;
	S.Gear = Move->GetCurrentGear();
	S.Rpm = Move->GetEngineRotationSpeed();
	S.ContactMask = 0;
	S.AbsMask = 0;
	for (int32 i = 0; i < Move->Wheels.Num() && i < 16; ++i)
	{
		const FWheelStatus& WS = Move->GetWheelState(i);
		if (WS.bInContact) { S.ContactMask |= (1 << i); }
		if (WS.bABSActivated) { S.AbsMask |= (1 << i); }
	}
	MaxVSeenKmh = FMath::Max(MaxVSeenKmh, FMath::Abs(S.VKmh));
	Samples.Add(S);
}

void ATrafficVehicleTestBench::UpdateChaseCamera(float Dt)
{
	if (!Vehicle)
	{
		return;
	}
	const FVector Loc = Vehicle->GetActorLocation();
	FVector Fwd = Vehicle->GetActorForwardVector();
	Fwd.Z = 0.f;
	Fwd = Fwd.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
	const FVector Desired = Loc - Fwd * 1000.f + FVector(0.f, 0.f, 380.f);
	const FVector Cur = Camera->GetComponentLocation();
	const bool bJump = FVector::DistSquared(Cur, Desired) > FMath::Square(5000.f);
	const FVector NewLoc = bJump ? Desired : FMath::VInterpTo(Cur, Desired, Dt, 4.f);
	Camera->SetWorldLocationAndRotation(NewLoc, (Loc + FVector(0.f, 0.f, 80.f) - NewLoc).Rotation());
}

// ============================================================================
// Pruebas
// ============================================================================

namespace
{
	int32 CountBitsMask(int32 M) { return FMath::CountBits(static_cast<uint64>(M)); }
}

bool ATrafficVehicleTestBench::TickAcel(float Dt)
{
	float Err = 0.f;
	const float Steer = FollowPath(Path, 1500.f, &Err);
	SetInputs(1.f, 0.f, Steer);
	Record(Err);
	const float V = Samples.Last().VKmh;

	// Comprobacion del rig: al pasar de 20 km/h, cuanto gira en pantalla la rueda trasera en 3 pasos
	// frente a lo que deberia girar (v / r). 0 = la rueda no rueda visualmente (AnimBP / huesos).
	USkeletalMeshComponent* Mesh = Vehicle->FindComponentByClass<USkeletalMeshComponent>();
	const FName RearBone = Move->WheelSetups.Num() > 2 ? Move->WheelSetups[2].BoneName : NAME_None;
	if (!bFlag2 && Mesh && RearBone != NAME_None && Mesh->GetBoneIndex(RearBone) != INDEX_NONE)
	{
		if (Count2 == 0 && V >= 20.f)
		{
			RigQuat0 = Mesh->GetBoneQuaternion(RearBone, EBoneSpaces::ComponentSpace);
			Count2 = 1;
			Acc1 = 0.f;
			if (Move->GetWheelState(0).PhysMaterial.IsValid())
			{
				Metric(TEXT("FriccionSueloEnMarcha"), Move->GetWheelState(0).PhysMaterial->Friction, Move->GetWheelState(0).PhysMaterial->GetName());
			}
			else
			{
				Metric(TEXT("FriccionSueloEnMarcha"), 1.0, TEXT("sin material fisico: Chaos usa 1,0"));
			}
		}
		else if (Count2 > 0)
		{
			const float RadiusCm = (Move->Wheels.Num() > 2 && Move->Wheels[2]) ? Move->Wheels[2]->WheelRadius : 33.f;
			Acc1 += FMath::RadiansToDegrees((V / 3.6f) / FMath::Max(RadiusCm / 100.f, 0.1f) * Dt);
			if (++Count2 == 4)
			{
				bFlag2 = true;
				const FQuat Q1 = Mesh->GetBoneQuaternion(RearBone, EBoneSpaces::ComponentSpace);
				Metric(TEXT("Rig_GiroVisualRueda"), FMath::RadiansToDegrees(RigQuat0.AngularDistance(Q1)),
					FString::Printf(TEXT("grados en 3 pasos (fisica: %.0f; 0 = no rueda en pantalla)"), Acc1));
			}
		}
	}

	if (!bFlag1 && V >= 50.f)
	{
		bFlag1 = true;
		Metric(TEXT("t_0_50"), RunTime, TEXT("s"));
	}
	if (V >= 100.f)
	{
		Metric(TEXT("t_0_100"), RunTime, TEXT("s"));
		Metric(TEXT("Marcha_a_100"), Samples.Last().Gear, TEXT(""));
		FinishRun(TEXT("ok"));
		return true;
	}
	if (RunTime > 40.f)
	{
		Metric(TEXT("VelocidadAlcanzada"), V, TEXT("km/h"));
		FinishRun(TEXT("no alcanza 100 km/h en 40 s"));
		return true;
	}
	return false;
}

bool ATrafficVehicleTestBench::TickFrenada(float Dt)
{
	float Err = 0.f;
	const float Steer = FollowPath(Path, 1500.f, &Err);
	const float V = Move->GetForwardSpeed() * 0.036f;

	if (Step == 0)
	{
		SetInputs(1.f, 0.f, Steer);
		Record(Err);
		if (V >= 100.f)
		{
			Step = 1;
			StepTime = 0.f;
			const FVector L = Vehicle->GetActorLocation();
			MarkPos = FVector2D(L.X, L.Y);
			MarkTime = RunTime;
			MarkYaw = Vehicle->GetActorRotation().Yaw;
			Metric(TEXT("VelocidadInicio"), V, TEXT("km/h"));
		}
		else if (RunTime > 40.f)
		{
			FinishRun(TEXT("no alcanza 100 km/h"));
			return true;
		}
		return false;
	}

	SetInputs(0.f, 1.f, Steer);
	Record(Err);
	const FSample& S = Samples.Last();
	Peak1 = FMath::Max(Peak1, -S.AxG);
	Peak2 = FMath::Max(Peak2, FMath::Abs(S.PathErr));
	if (S.AbsMask) { ++Count1; }
	++Count2;
	// Por eje: par de freno aplicado y tiempo deslizando (recorte del circulo de friccion).
	for (int32 i = 0; i < Move->Wheels.Num() && i < WheelIsFront.Num(); ++i)
	{
		const FWheelStatus& WS = Move->GetWheelState(i);
		const int32 Ax = WheelIsFront[i] ? 0 : 1;
		BrakeAxleTorque[Ax] += WS.BrakeTorque;
		BrakeAxleSkid[Ax] += WS.bIsSkidding ? 1.f : 0.f;
		BrakeAxleN[Ax] += 1.f;
	}
	{
		float SumLoad = 0.f;
		for (int32 i = 0; i < Move->Wheels.Num(); ++i) { SumLoad += Move->GetWheelState(i).SpringForce; }
		UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent());
		const float M = Prim ? Prim->GetMass() : 1.f;
		Acc1 += SumLoad / FMath::Max(M * GCms2, 1.f);
	}

	if (V < 0.5f || StepTime > 20.f)
	{
		const FVector L = Vehicle->GetActorLocation();
		const float D = FVector2D::Distance(MarkPos, FVector2D(L.X, L.Y)) / 100.f;
		Metric(TEXT("Distancia_100_0"), D, TEXT("m"));
		Metric(TEXT("Tiempo_100_0"), StepTime, TEXT("s"));
		Metric(TEXT("DecelMedia"), D > 0.1f ? FMath::Square(100.f / 3.6f) / (2.f * D) / 9.81f : 0.f, TEXT("g"));
		Metric(TEXT("DecelPico"), Peak1, TEXT("g"));
		Metric(TEXT("DesvioLateralMax"), Peak2 / 100.f, TEXT("m"));
		Metric(TEXT("DesvioRumbo"), FMath::Abs(FRotator::NormalizeAxis(Vehicle->GetActorRotation().Yaw - MarkYaw)), TEXT("grados"));
		Metric(TEXT("ABS_activo"), Count2 ? 100.f * Count1 / Count2 : 0.f, TEXT("% del tiempo"));
		Metric(TEXT("CargaAgarre_Frenando"), Count2 ? Acc1 / Count2 : 0.f, TEXT("suma de cargas de rueda / peso, media al frenar"));
		for (int32 Ax = 0; Ax < 2; ++Ax)
		{
			const float N = FMath::Max(BrakeAxleN[Ax], 1.f);
			Metric(Ax == 0 ? TEXT("Freno_ParMedioDel") : TEXT("Freno_ParMedioTras"), BrakeAxleTorque[Ax] / N,
				FString::Printf(TEXT("Nm por rueda (deslizando el %.0f%% del tiempo)"), 100.f * BrakeAxleSkid[Ax] / N));
		}
		FinishRun(V < 0.5f ? TEXT("ok") : TEXT("no se detiene en 20 s"));
		return true;
	}
	return false;
}

bool ATrafficVehicleTestBench::TickRadio(float Dt)
{
	const float V = Move->GetForwardSpeed() * 0.036f;
	const float TargetKmh = FMath::Min(20.f + 1.0f * RunTime, 150.f);   // rampa de 1 km/h por segundo
	float Brake = 0.f;
	const float Thr = SpeedControl(TargetKmh, Brake);
	float Err = 0.f;
	const float Steer = FollowPath(Path, 1000.f, &Err);
	SetInputs(Thr, Brake, Steer);

	const FVector L = Vehicle->GetActorLocation();
	const float RadErr = FVector2D::Distance(FVector2D(L.X, L.Y), SkidCenter) - SkidRadiusCm;
	Record(RadErr);
	const FSample& S = Samples.Last();
	const float Ay = FMath::Abs(S.AyG);
	const float AbsRoll = FMath::Abs(S.Roll);

	// Deriva del vehiculo (angulo entre la velocidad y el morro).
	float Beta = 0.f;
	if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(Vehicle->GetRootComponent()))
	{
		const FVector Vel = Prim->GetPhysicsLinearVelocity();
		if (Vel.Size2D() > 300.f)
		{
			Beta = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Vel, Vehicle->GetActorRightVector()),
				FVector::DotProduct(Vel, Vehicle->GetActorForwardVector())));
		}
	}

	static FLinFit RollFit, SteerFit;
	if (Samples.Num() == 1)
	{
		RollFit = FLinFit();
		SteerFit = FLinFit();
	}
	if (FMath::Abs(RadErr) < 200.f && Ay > 0.1f && Ay < 0.4f)
	{
		RollFit.Add(Ay, AbsRoll);
		SteerFit.Add(Ay, 0.5f * (FMath::Abs(S.SteerL) + FMath::Abs(S.SteerR)));
	}
	// g lateral sostenida (media movil ~0,5 s) y solo en giro estable: sin derrapar ni salirse del radio.
	AySlowG = Samples.Num() == 1 ? Ay : Smooth(AySlowG, Ay, Dt, 0.5f);
	if (FMath::Abs(RadErr) < 200.f && FMath::Abs(Beta) < 6.f && AySlowG > Peak1)
	{
		Peak1 = AySlowG;
		Peak2 = V;
	}
	Peak3 = FMath::Max(Peak3, AbsRoll);
	Acc1 = FMath::Max(Acc1, FMath::Abs(Beta));

	// Elevacion de las dos ruedas interiores (giro a derechas: interiores = derechas).
	int32 InnerUp = 0, Inner = 0;
	for (int32 i = 0; i < WheelIsLeft.Num(); ++i)
	{
		if (!WheelIsLeft[i])
		{
			++Inner;
			if (!(S.ContactMask & (1 << i))) { ++InnerUp; }
		}
	}
	if (Inner > 0 && InnerUp == Inner) { ++Count1; } else { Count1 = 0; }
	if (!bFlag1 && Count1 >= 3)
	{
		bFlag1 = true;
		Metric(TEXT("Ay_ElevacionRuedas"), Ay, TEXT("g (dos ruedas interiores en el aire)"));
		Metric(TEXT("V_ElevacionRuedas"), V, TEXT("km/h"));
	}

	OffPathTime = FMath::Abs(RadErr) > 600.f ? OffPathTime + Dt : 0.f;

	FString Outcome;
	if (AbsRoll > 50.f || FMath::Abs(S.Pitch) > 50.f)        { Outcome = TEXT("VUELCO"); }
	else if (FMath::Abs(Beta) > 30.f)                         { Outcome = TEXT("trompo (deriva > 30 grados)"); }
	else if (OffPathTime > 1.0f)                              { Outcome = RadErr > 0.f ? TEXT("limite: se abre (subviraje)") : TEXT("limite: se cierra (sobreviraje)"); }
	else if (TargetKmh >= 150.f && RunTime > 135.f)           { Outcome = TEXT("tope de velocidad sin perder la trazada"); }
	else if (RunTime > 200.f)                                 { Outcome = TEXT("tiempo agotado"); }

	if (!Outcome.IsEmpty())
	{
		Metric(TEXT("AyMax"), Peak1, TEXT("g (manteniendo R=40 m)"));
		Metric(TEXT("V_AyMax"), Peak2, TEXT("km/h"));
		Metric(TEXT("GradienteBalanceo"), RollFit.Slope(), TEXT("grados/g (0,1-0,4 g)"));
		Metric(TEXT("GradienteSubviraje"), SteerFit.Slope(), TEXT("grados de rueda/g (0,1-0,4 g)"));
		Metric(TEXT("BalanceoMax"), Peak3, TEXT("grados"));
		Metric(TEXT("DerivaMax"), Acc1, TEXT("grados"));
		Metric(TEXT("ElevacionRuedas"), bFlag1 ? 1 : 0, TEXT("1 = si"));
		FinishRun(Outcome);
		return true;
	}
	return false;
}

bool ATrafficVehicleTestBench::TickEscalon(float Dt)
{
	const float Target = Queue[RunIndex].Param;
	const float V = Move->GetForwardSpeed() * 0.036f;
	float Err = 0.f;

	if (Step == 0)
	{
		float Brake = 0.f;
		const float Thr = SpeedControl(Target, Brake);
		const float Steer = FollowPath(Path, 1500.f, &Err);
		SetInputs(Thr, Brake, Steer);
		Record(Err);
		StepTime = FMath::Abs(V - Target) < 1.5f ? StepTime : 0.f;
		if (StepTime >= RunUpHoldSec)
		{
			Step = 1;
			StepTime = 0.f;
			MarkTime = RunTime;
			PeakWheelAngle = 0.f;
			Acc1 = LastThr;   // acelerador constante durante la maniobra (ISO 7401)
			// Angulo de rueda para ~4 m/s^2 en un vehiculo neutro: delta = L * a / v^2.
			const float Vms = FMath::Max(V / 3.6f, 5.f);
			Peak3 = FMath::RadiansToDegrees((WheelbaseCm / 100.f) * 4.f / (Vms * Vms));
			Metric(TEXT("VelocidadInicio"), V, TEXT("km/h"));
			Metric(TEXT("AnguloRuedaEscalon"), Peak3, TEXT("grados"));
		}
		else if (RunTime > 60.f)
		{
			FinishRun(TEXT("no estabiliza la velocidad"));
			return true;
		}
		return false;
	}

	const float Ramp = FMath::Clamp(StepTime / 0.15f, 0.f, 1.f);
	SetInputs(Acc1, 0.f, SteerForWheelAngleDeg(Peak3 * Ramp));
	Record(0.f);

	if (StepTime >= 4.0f)
	{
		// Metricas a partir de la serie: guinada estacionaria (ultimo segundo), pico y tiempos.
		float WSS = 0.f, AySS = 0.f, RollSS = 0.f;
		int32 NSS = 0;
		float WPeak = 0.f, T90 = -1.f, TPeak = 0.f;
		for (const FSample& S : Samples)
		{
			if (S.T >= MarkTime + 3.0f)
			{
				WSS += S.YawRateDps; AySS += S.AyG; RollSS += S.Roll; ++NSS;
			}
		}
		if (NSS > 0) { WSS /= NSS; AySS /= NSS; RollSS /= NSS; }
		const float Sign = WSS >= 0.f ? 1.f : -1.f;
		for (const FSample& S : Samples)
		{
			if (S.T < MarkTime) { continue; }
			const float W = S.YawRateDps * Sign;
			if (T90 < 0.f && W >= 0.9f * FMath::Abs(WSS)) { T90 = S.T - MarkTime - 0.075f; }
			if (W > WPeak) { WPeak = W; TPeak = S.T - MarkTime - 0.075f; }
		}
		Metric(TEXT("GuinadaEstacionaria"), FMath::Abs(WSS), TEXT("grados/s"));
		Metric(TEXT("AyEstacionaria"), FMath::Abs(AySS), TEXT("g"));
		Metric(TEXT("BalanceoEstacionario"), FMath::Abs(RollSS), TEXT("grados"));
		Metric(TEXT("TiempoRespuesta90"), T90, TEXT("s (desde el 50 % del volante)"));
		Metric(TEXT("TiempoPicoGuinada"), TPeak, TEXT("s"));
		Metric(TEXT("SobreoscilacionGuinada"), FMath::Abs(WSS) > 0.1f ? 100.f * (WPeak - FMath::Abs(WSS)) / FMath::Abs(WSS) : 0.f, TEXT("%"));
		Metric(TEXT("AnguloRuedaAlcanzado"), PeakWheelAngle, TEXT("grados"));
		Metric(TEXT("GananciaGuinada"), Peak3 > 0.01f ? FMath::Abs(WSS) / Peak3 : 0.f, TEXT("(grados/s) por grado de rueda"));
		FinishRun(TEXT("ok"));
		return true;
	}
	return false;
}

bool ATrafficVehicleTestBench::TickAnzuelo(float Dt)
{
	const float Target = Queue[RunIndex].Param;
	const float V = Move->GetForwardSpeed() * 0.036f;
	float Err = 0.f;

	if (Step == 0)
	{
		float Brake = 0.f;
		const float Thr = SpeedControl(Target, Brake);
		const float Steer = FollowPath(Path, 1500.f, &Err);
		SetInputs(Thr, Brake, Steer);
		Record(Err);
		StepTime = FMath::Abs(V - Target) < 1.5f ? StepTime : 0.f;
		if (StepTime >= RunUpHoldSec)
		{
			Step = 1;
			StepTime = 0.f;
			MarkTime = RunTime;
			MarkYaw = Vehicle->GetActorRotation().Yaw;
			PeakWheelAngle = 0.f;
			Metric(TEXT("VelocidadInicio"), V, TEXT("km/h"));
		}
		else if (RunTime > 60.f)
		{
			FinishRun(TEXT("no estabiliza la velocidad"));
			return true;
		}
		return false;
	}

	// Perfil NHTSA (angulo de rueda): izquierda hasta -A, espera, contravolante hasta +A, mantener.
	const float A = FishhookAngleDeg;
	const float T1 = A / FishhookRateDps;
	const float T2 = T1 + FishhookDwellSec;
	const float T3 = T2 + 2.f * A / FishhookRateDps;
	const float T4 = T3 + 3.0f;
	const float t = StepTime;
	float Delta;
	if (t < T1)      { Delta = -FishhookRateDps * t; }
	else if (t < T2) { Delta = -A; }
	else if (t < T3) { Delta = -A + FishhookRateDps * (t - T2); }
	else             { Delta = A; }
	SetInputs(0.f, 0.f, SteerForWheelAngleDeg(Delta));
	Record(0.f);
	const FSample& S = Samples.Last();

	Peak1 = FMath::Max(Peak1, FMath::Abs(S.Roll));
	Peak2 = FMath::Max(Peak2, FMath::Abs(S.AyG));
	// Elevacion: las dos ruedas de un mismo lado sin contacto durante >= 3 pasos.
	int32 LeftUp = 0, RightUp = 0, NL = 0, NR = 0;
	for (int32 i = 0; i < WheelIsLeft.Num(); ++i)
	{
		const bool bUp = !(S.ContactMask & (1 << i));
		if (WheelIsLeft[i]) { ++NL; LeftUp += bUp; } else { ++NR; RightUp += bUp; }
	}
	const bool bLift = (NL > 0 && LeftUp == NL) || (NR > 0 && RightUp == NR);
	Count1 = bLift ? Count1 + 1 : 0;
	if (Count1 >= 3) { bFlag1 = true; }
	if (bLift) { Acc1 += Dt; }
	const float YawChange = FMath::Abs(FRotator::NormalizeAxis(Vehicle->GetActorRotation().Yaw - MarkYaw));
	Peak3 = FMath::Max(Peak3, YawChange);

	const bool bRolled = FMath::Abs(S.Roll) > 60.f || FMath::Abs(S.Pitch) > 60.f;
	if (bRolled && !bFlag2)
	{
		bFlag2 = true;
		StepTime = FMath::Max(StepTime, T4 - 1.0f);   // un segundo mas para verlo y terminar
	}

	if (StepTime >= T4)
	{
		Metric(TEXT("BalanceoMax"), Peak1, TEXT("grados"));
		Metric(TEXT("AyMax"), Peak2, TEXT("g"));
		Metric(TEXT("ElevacionDosRuedas"), bFlag1 ? 1 : 0, TEXT("1 = si (criterio NHTSA)"));
		Metric(TEXT("TiempoEnElevacion"), Acc1, TEXT("s"));
		Metric(TEXT("CambioRumboMax"), Peak3, TEXT("grados"));
		Metric(TEXT("AnguloRuedaAlcanzado"), PeakWheelAngle, FString::Printf(TEXT("grados (pedido %.0f)"), FishhookAngleDeg));
		FinishRun(bFlag2 ? TEXT("VUELCO") : (bFlag1 ? TEXT("eleva dos ruedas") : TEXT("ok (sin elevacion)")));
		return true;
	}
	return false;
}

bool ATrafficVehicleTestBench::TickIso3888(float Dt)
{
	const float Target = Queue[RunIndex].Param;
	float Brake = 0.f;
	const float Thr = SpeedControl(Target, Brake);
	const float Vms = FMath::Max(Move->GetForwardSpeed() / 100.f, 1.f);
	float Err = 0.f;
	const float Steer = FollowPath(Path, FMath::Clamp(0.5f * Vms * 100.f, 600.f, 1500.f), &Err);
	SetInputs(Thr, Brake, Steer);
	Record(Err);
	const FSample& S = Samples.Last();

	// Posicion a lo largo de la prueba (U = 0 al inicio del primer pasillo de conos).
	const FVector L = Vehicle->GetActorLocation();
	const float U = (L.X - Start2D.X) - 40000.f;
	const float Y = L.Y - Start2D.Y;

	if (U >= 0.f && !bFlag2)
	{
		bFlag2 = true;
		MarkTime = RunTime;
		Metric(TEXT("VelocidadEntrada"), S.VKmh, TEXT("km/h"));
	}
	if (U >= 0.f && U <= 12500.f)
	{
		// Pasillos de conos ISO 3888-1 (b = anchura del vehiculo).
		const float B = WidthCm;
		float Center = 0.f, Width = 0.f;
		if (U <= 1500.f)                    { Center = 0.f;    Width = 1.1f * B + 25.f; }
		else if (U >= 4500.f && U <= 7000.f) { Center = -350.f; Width = B + 100.f; }
		else if (U >= 9500.f)               { Center = 0.f;    Width = 1.3f * B + 25.f; }
		if (Width > 0.f)
		{
			const float Exceed = FMath::Abs(Y - Center) + 0.5f * B - 0.5f * Width;
			if (Exceed > 0.f) { ++Count1; Acc1 = FMath::Max(Acc1, Exceed); }
		}
		Peak1 = FMath::Max(Peak1, FMath::Abs(S.Roll));
		Peak2 = FMath::Max(Peak2, FMath::Abs(S.AyG));
		Peak3 = FMath::Max(Peak3, FMath::Abs(S.PathErr));
		int32 LeftUp = 0, RightUp = 0, NL = 0, NR = 0;
		for (int32 i = 0; i < WheelIsLeft.Num(); ++i)
		{
			const bool bUp = !(S.ContactMask & (1 << i));
			if (WheelIsLeft[i]) { ++NL; LeftUp += bUp; } else { ++NR; RightUp += bUp; }
		}
		if ((NL > 0 && LeftUp == NL) || (NR > 0 && RightUp == NR)) { ++Count2; }
	}

	const bool bRolled = FMath::Abs(S.Roll) > 60.f || FMath::Abs(S.Pitch) > 60.f;
	if (U > 12500.f + 2000.f || bRolled || RunTime > 90.f)
	{
		Metric(TEXT("ConosTocados"), Count1 > 0 ? 1 : 0, TEXT("1 = sale del pasillo"));
		Metric(TEXT("ExcesoPasilloMax"), Acc1 / 100.f, TEXT("m"));
		Metric(TEXT("ErrorTrayectoriaMax"), Peak3 / 100.f, TEXT("m"));
		Metric(TEXT("BalanceoMax"), Peak1, TEXT("grados"));
		Metric(TEXT("AyMax"), Peak2, TEXT("g"));
		Metric(TEXT("ElevacionDosRuedas"), Count2 >= 3 ? 1 : 0, TEXT("1 = si"));
		FinishRun(bRolled ? TEXT("VUELCO") : (RunTime > 90.f ? TEXT("tiempo agotado") : (Count1 > 0 ? TEXT("toca conos") : TEXT("ok"))));
		return true;
	}
	return false;
}

// ============================================================================
// Salida
// ============================================================================

void ATrafficVehicleTestBench::Metric(const FString& Name, double Value, const FString& Unit)
{
	const FRun& R = Queue[RunIndex];
	const FString Line = FString::Printf(TEXT("%s,%s,%s,%.0f,%s,%.4f,\"%s\""),
		*R.ClassName, *R.Config, *R.Test, R.Param, *Name, Value, *Unit);
	PendingMetrics.Add(Line);
	UE_LOG(LogVehicleTest, Display, TEXT("VTEST %s %s %s%.0f %s = %.3f %s"),
		*R.ClassName, *R.Config, *R.Test, R.Param, *Name, Value, *Unit);
}

void ATrafficVehicleTestBench::WriteSeries()
{
	if (Samples.Num() == 0)
	{
		return;
	}
	const FRun& R = Queue[RunIndex];
	FString Csv = TEXT("t,x_m,y_m,v_kmh,ax_g,ay_g,guinada_dps,balanceo,cabeceo,volante,giro_izq,giro_der,acel,freno,error_cm,marcha,rpm,ruedas_contacto,abs\n");
	Csv.Reserve(Samples.Num() * 120);
	for (const FSample& S : Samples)
	{
		Csv += FString::Printf(TEXT("%.3f,%.2f,%.2f,%.2f,%.3f,%.3f,%.2f,%.2f,%.2f,%.3f,%.2f,%.2f,%.2f,%.2f,%.1f,%d,%.0f,%d,%d\n"),
			S.T, S.X, S.Y, S.VKmh, S.AxG, S.AyG, S.YawRateDps, S.Roll, S.Pitch, S.SteerIn, S.SteerL, S.SteerR,
			S.Thr, S.Brk, S.PathErr, S.Gear, S.Rpm, CountBitsMask(S.ContactMask), S.AbsMask);
	}
	const FString File = OutDir / FString::Printf(TEXT("%s_%s_%s%.0f.csv"), *R.ClassName, *R.Config, *R.Test, R.Param);
	FFileHelper::SaveStringToFile(Csv, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}
