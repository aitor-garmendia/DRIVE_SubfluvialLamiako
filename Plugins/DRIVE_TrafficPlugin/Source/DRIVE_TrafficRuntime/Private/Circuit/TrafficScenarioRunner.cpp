#include "Circuit/TrafficScenarioRunner.h"
#include "Components/TrafficVehicleLightsComponent.h"

#include "EngineUtils.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformMisc.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Components/SplineComponent.h"
#include "ChaosVehicleMovementComponent.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/TrafficIntersectionController.h"
#include "Components/TrafficRoundaboutController.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"

// Definido en Benchmark/TrafficBenchmark.cpp (motivo por el que un coche esta parado).
FString TrafficClassifyStoppedCar(const ATrafficCar* Car);

DEFINE_LOG_CATEGORY_STATIC(LogTrafficScenario, Log, All);

namespace
{
	const TCHAR* DefaultScenarioClass = TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_SeatLeon.BP_TrafficCar_SeatLeon_C");

	// Distancia minima entre las huellas de dos coches (tres circulos a lo largo de cada uno); < 0 = contacto.
	float FootprintGapCm(const ATrafficCar* A, const ATrafficCar* B)
	{
		auto Circles = [](const ATrafficCar* C, FVector Out[3])
		{
			const FVector L = C->GetActorLocation();
			const FVector F = C->GetActorForwardVector().GetSafeNormal2D();
			const float Off = FMath::Max(0.f, C->VehicleLengthCm * 0.5f - 92.f);
			Out[0] = L; Out[1] = L + F * Off; Out[2] = L - F * Off;
		};
		FVector CA[3], CB[3];
		Circles(A, CA);
		Circles(B, CB);
		float Best = BIG_NUMBER;
		for (const FVector& PA : CA)
		{
			for (const FVector& PB : CB)
			{
				Best = FMath::Min(Best, FVector::Dist2D(PA, PB) - 2.f * 92.f);
			}
		}
		return Best;
	}
}

ATrafficScenarioRunner::ATrafficScenarioRunner()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void ATrafficScenarioRunner::BeginPlay()
{
	Super::BeginPlay();
	FString Name;
	if (FParse::Value(FCommandLine::Get(), TEXT("TrafficScenario="), Name))
	{
		ScenarioName = Name.ToLower();
	}
	bQuit = FParse::Param(FCommandLine::Get(), TEXT("TrafficScenarioQuit"));

	const FString Dir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("TrafficScenarios"));
	IFileManager::Get().MakeDirectory(*Dir, true);
	OutFile = Dir / FString::Printf(TEXT("%s_%s.csv"), *ScenarioName, *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
	Csv = TEXT("t,coche,carril,s_cm,dist_fin_cm,dist_linea_cm,x,y,kmh,objetivo_kmh,acel,freno,marcha,limita,permiso,est_glorieta,est_cruce,lider,hueco_lider_cm,sensor_por,sensor_hueco_cm,lim_glorieta,lim_cruce,lim_lider,lim_curva,lim_fin,lim_libre,lim_sensor\n");
}

ASplineRoad* ATrafficScenarioRunner::FindLaneByLabel(const FString& Label) const
{
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
#if WITH_EDITOR
		if (It->GetActorLabel() == Label)
#else
		if (It->GetName() == Label)
#endif
		{
			return *It;
		}
	}
	return nullptr;
}

void ATrafficScenarioRunner::SpawnScenario()
{
	// Camara sobre el elemento que se prueba (el jugador aparece junto al cruce en T).
	if (APlayerController* PC = GetWorld() ? GetWorld()->GetFirstPlayerController() : nullptr)
	{
		const bool bRoundabout = ScenarioName.StartsWith(TEXT("glorieta"));
		FVector Center = bRoundabout ? FVector(0.f, 17200.f, 0.f) : FVector(0.f, -17200.f, 0.f);
		FVector Eye = Center + (bRoundabout ? FVector(0.f, -5500.f, 5000.f) : FVector(-3500.f, 3500.f, 3500.f));
		// Camara a medida (p. ej. baja y cerca para ver las luces): -TrafficScenarioEye=X,Y,Z -TrafficScenarioLook=X,Y,Z (cm).
		auto ParseVec = [](const TCHAR* Key, FVector& Out)
		{
			FString V;
			if (FParse::Value(FCommandLine::Get(), Key, V, false))
			{
				TArray<FString> P;
				V.ParseIntoArray(P, TEXT(","));
				if (P.Num() == 3)
				{
					Out = FVector(FCString::Atof(*P[0]), FCString::Atof(*P[1]), FCString::Atof(*P[2]));
				}
			}
		};
		ParseVec(TEXT("TrafficScenarioEye="), Eye);
		ParseVec(TEXT("TrafficScenarioLook="), Center);
		const FRotator Rot = (Center - Eye).Rotation();
		if (APawn* Pawn = PC->GetPawn())
		{
			Pawn->SetActorLocationAndRotation(Eye, Rot, false, nullptr, ETeleportType::TeleportPhysics);
		}
		PC->SetControlRotation(Rot);
	}

	TArray<FSpawnDef> Defs;
	const FString& S = ScenarioName;
	if (S == TEXT("ceda1"))
	{
		Defs = { { TEXT("Transversal_Glorieta_a_T_Acceso"), 12000.f } };
		DurationSec = 35.f;
	}
	else if (S == TEXT("ceda2"))
	{
		Defs = { { TEXT("Transversal_Glorieta_a_T_Acceso"), 12000.f },
			{ TEXT("Exterior_GlorietaE_a_T_Acceso"), 15000.f }, { TEXT("Exterior_GlorietaO_a_T_Acceso"), 17000.f } };
		DurationSec = 40.f;
	}
	else if (S == TEXT("cedacola"))
	{
		Defs = { { TEXT("Transversal_Glorieta_a_T_Acceso"), 9000.f }, { TEXT("Transversal_Glorieta_a_T_Acceso"), 11000.f },
			{ TEXT("Transversal_Glorieta_a_T_Acceso"), 13000.f },
			{ TEXT("Exterior_GlorietaE_a_T_Acceso"), 12000.f }, { TEXT("Exterior_GlorietaO_a_T_Acceso"), 14000.f },
			{ TEXT("Exterior_GlorietaE_a_T_Acceso"), 9000.f } };
		DurationSec = 50.f;
	}
	else if (S == TEXT("glorieta1"))
	{
		Defs = { { TEXT("Exterior_T_a_GlorietaO_Acceso"), 12000.f } };
		DurationSec = 60.f;
	}
	else if (S == TEXT("glorieta2"))
	{
		Defs = { { TEXT("Exterior_T_a_GlorietaO_Acceso"), 12000.f },
			{ TEXT("Exterior_T_a_GlorietaE_Acceso"), 6000.f }, { TEXT("Exterior_T_a_GlorietaE_Acceso"), 8500.f },
			{ TEXT("Transversal_T_a_Glorieta_Acceso"), 7000.f } };
		DurationSec = 60.f;
	}
	else if (S == TEXT("glorietasat") || S == TEXT("cedasat"))
	{
		StartFeed();
		return;
	}
	else if (S == TEXT("glorieta3"))
	{
		for (const TCHAR* L : { TEXT("Exterior_T_a_GlorietaO_Acceso"), TEXT("Exterior_T_a_GlorietaE_Acceso"), TEXT("Transversal_T_a_Glorieta_Acceso") })
		{
			Defs.Add({ L, 6000.f });
			Defs.Add({ L, 8000.f });
			Defs.Add({ L, 10000.f });
		}
		DurationSec = 90.f;
	}
	else
	{
		UE_LOG(LogTrafficScenario, Error, TEXT("ESCENARIO desconocido: %s"), *S);
		bFinished = true;
		return;
	}

	FString ClassPath = DefaultScenarioClass;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioClass="), ClassPath);
	UClass* Cls = LoadClass<ATrafficCar>(nullptr, *ClassPath);
	if (!Cls)
	{
		UE_LOG(LogTrafficScenario, Error, TEXT("ESCENARIO no se encuentra la clase %s"), *ClassPath);
		bFinished = true;
		return;
	}

	UWorld* W = GetWorld();
	for (const FSpawnDef& D : Defs)
	{
		ASplineRoad* Lane = FindLaneByLabel(D.LaneLabel);
		if (!Lane || !Lane->Spline)
		{
			UE_LOG(LogTrafficScenario, Error, TEXT("ESCENARIO no se encuentra el carril %s"), D.LaneLabel);
			continue;
		}
		const float Len = Lane->Spline->GetSplineLength();
		const float SAt = FMath::Clamp(Len - D.DistFromEndCm, 300.f, Len - 300.f);
		const FTransform T(Lane->Spline->GetRotationAtDistanceAlongSpline(SAt, ESplineCoordinateSpace::World),
			Lane->Spline->GetLocationAtDistanceAlongSpline(SAt, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));
		ATrafficCar* Car = W->SpawnActorDeferred<ATrafficCar>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Car)
		{
			continue;
		}
		Car->bUsePooling = true;
		Car->bAutoActivateOnBeginPlay = false;
		Car->FinishSpawning(T);
		Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Road);
		Car->ActivateFromPool(Lane, SAt, nullptr);

		FTracked TR;
		TR.Car = Car;
		TR.Name = FString::Printf(TEXT("C%d_%s"), Tracked.Num(), D.LaneLabel);
		TR.StartLane = Lane;
		Tracked.Add(TR);
		UE_LOG(LogTrafficScenario, Display, TEXT("ESCENARIO %s: %s en %s a %.0f m del final"), *S, *TR.Name, D.LaneLabel, D.DistFromEndCm / 100.f);
	}
	bSpawned = true;
}

float ATrafficScenarioRunner::DistToLineCm(const ATrafficCar* Car, const ASplineRoad* Lane, float& OutDistToEnd)
{
	OutDistToEnd = -1.f;
	if (!Car || !Lane || !Lane->Spline)
	{
		return BIG_NUMBER;
	}
	const float Len = Lane->Spline->GetSplineLength();
	const float S = Lane->Spline->GetDistanceAlongSplineAtLocation(Car->GetActorLocation(), ESplineCoordinateSpace::World);
	// Frente del coche.
	OutDistToEnd = Len - S - Car->VehicleLengthCm * 0.5f;
	if (Lane->bIsRoundaboutApproach)
	{
		return OutDistToEnd - Lane->RoundaboutStopLineDistanceCm;
	}
	if (Lane->bIsIntersectionApproach && Lane->IntersectionController)
	{
		return OutDistToEnd - Lane->IntersectionController->StopLineDistanceCm;
	}
	return BIG_NUMBER;
}

FString ATrafficScenarioRunner::LimitingTerm(const ATrafficCar* Car)
{
	const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
	struct FT { const TCHAR* N; float K; };
	const FT Terms[] = {
		{ TEXT("libre"), D.FreeKmh }, { TEXT("lider"), D.FollowKmh }, { TEXT("fin_carril"), D.EndOfLaneKmh },
		{ TEXT("curva"), D.CurvatureKmh }, { TEXT("obstaculo"), D.ObstacleKmh }, { TEXT("cruce"), D.IntersectionKmh },
		{ TEXT("glorieta"), D.RoundaboutKmh }, { TEXT("sensor"), D.SensorKmh } };
	const FT* M = &Terms[0];
	for (const FT& T : Terms)
	{
		if (T.K < M->K) M = &T;
	}
	FString Out = M->N;
	if (D.bEmergencyBrake) Out += TEXT("+frenazoTTC");
	if (D.bTickEarlyExit) Out += TEXT("+tickCortado");
	if (D.bRoundaboutStop) Out += TEXT("+paradaGlorieta");
	if (D.bManagedIntersectionStop) Out += TEXT("+paradaCruce");
	return Out;
}

void ATrafficScenarioRunner::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (bFinished)
	{
		return;
	}
	Elapsed += DeltaTime;
	if (!bSpawned)
	{
		if (Elapsed > 0.5f)
		{
			SpawnScenario();
			Elapsed = 0.f;
		}
		return;
	}
	if (bFeedMode)
	{
		FeedTick();
		SnapshotTimer -= DeltaTime;
		if (SnapshotTimer <= 0.f)
		{
			SnapshotTimer = 1.f;
			SatSnapshot();
		}
		TraceTimer -= DeltaTime;
		if (TraceTimer <= 0.f)
		{
			TraceTimer = 0.2f;
			FeedTrace();
		}
		// Tiempo con algun coche parado dentro del anillo.
		for (const TWeakObjectPtr<ATrafficCar>& W : FeedActive)
		{
			const ATrafficCar* C = W.Get();
			if (C && IsInFeedConflictZone(C) && FMath::Abs(C->GetForwardSpeedKmh()) < 1.f)
			{
				RingStoppedSec += DeltaTime;
				break;
			}
		}
	}
	else
	{
		SampleTimer -= DeltaTime;
		if (SampleTimer <= 0.f)
		{
			SampleTimer = 0.05f;
			Sample();
		}
	}
	if (Elapsed >= DurationSec)
	{
		Finish();
	}
}

void ATrafficScenarioRunner::Sample()
{
	for (FTracked& TR : Tracked)
	{
		ATrafficCar* Car = TR.Car.Get();
		if (!Car || !Car->IsPoolActive())
		{
			continue;
		}
		const ASplineRoad* Lane = Car->SplineActor;
		float DistEnd = -1.f;
		const float DLine = DistToLineCm(Car, Lane, DistEnd);
		const float Kmh = Car->GetForwardSpeedKmh();
		const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
		UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(Car->GetVehicleMovementComponent());

		int32 Permission = -1;
		if (Lane && Lane->bIsRoundaboutApproach && Lane->RoundaboutController)
		{
			Permission = Lane->RoundaboutController->HasEnterPermission(Car) ? 1 : 0;
		}
		else if (Lane && Lane->bIsIntersectionApproach && Lane->IntersectionController)
		{
			Permission = Lane->IntersectionController->HasEnterPermission(Car) ? 1 : 0;
		}

		FString LaneName = TEXT("-");
		if (Lane)
		{
#if WITH_EDITOR
			LaneName = Lane->GetActorLabel();
#else
			LaneName = Lane->GetName();
#endif
		}
		if (LaneName != TR.LastLaneName)
		{
			TR.LaneHistory.Add(LaneName);
			TR.LastLaneName = LaneName;
		}

		Csv += FString::Printf(TEXT("%.2f,%s,%s,%.0f,%.0f,%.0f,%.0f,%.0f,%.2f,%.1f,%.2f,%.2f,%d,%s,%d,%d,%d,%s,%.0f,%s,%.0f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f,%.1f\n"),
			Elapsed, *TR.Name, *LaneName, Lane && Lane->Spline ? Car->GetCachedDistanceAlongSpline(Lane->Spline) : -1.f, DistEnd,
			DLine < 1.0e6f ? DLine : -99999.f, Car->GetActorLocation().X, Car->GetActorLocation().Y, Kmh, D.TargetKmh,
			MC ? MC->GetThrottleInput() : 0.f, MC ? MC->GetBrakeInput() : 0.f, MC ? MC->GetCurrentGear() : 0, *LimitingTerm(Car), Permission,
			(int32)Car->RoundaboutDriveState, (int32)Car->IntersectionDriveState, *GetNameSafe(Car->VehicleLeader), D.LeaderGapCm,
			*D.SensorBlocker, D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f,
			FMath::Min(D.RoundaboutKmh, 9999.f), FMath::Min(D.IntersectionKmh, 9999.f), FMath::Min(D.FollowKmh, 9999.f),
			FMath::Min(D.CurvatureKmh, 9999.f), FMath::Min(D.EndOfLaneKmh, 9999.f), FMath::Min(D.FreeKmh, 9999.f), FMath::Min(D.SensorKmh, 9999.f));

		// Comprobaciones en el carril de partida
		TR.MinKmh = FMath::Min(TR.MinKmh, Kmh);
		const bool bOnStart = Lane == TR.StartLane.Get();
		if (bOnStart && DLine < 1.0e6f)
		{
			if (Permission == 1 && TR.PermissionTime < 0.f)
			{
				TR.PermissionTime = Elapsed;
			}
			if (DLine > 0.f)
			{
				TR.MinKmhBeforeLine = FMath::Min(TR.MinKmhBeforeLine, Kmh);
			}
			else if (TR.CrossTime < 0.f)
			{
				TR.CrossTime = Elapsed;
			}
			// Paradas: solo despues de haber arrancado (el coche aparece parado); una parada = < 0,5 km/h durante
			// 0,3 s; termina al superar 1 km/h.
			TR.bHasMoved |= Kmh > 2.f;
			const bool bNowStopped = TR.bHasMoved && FMath::Abs(Kmh) < 0.5f;
			if (bNowStopped && !TR.bStopped)
			{
				TR.bStopped = true;
				TR.bStopCounted = false;
				TR.StopStartTime = Elapsed;
			}
			else if (!bNowStopped && TR.bStopped && Kmh > 1.f)
			{
				TR.bStopped = false;
			}
			if (TR.bStopped && !TR.bStopCounted && Elapsed - TR.StopStartTime >= 0.3f)
			{
				TR.bStopCounted = true;
				++TR.Stops;
				TR.StopLineDists.Add(DLine);
			}
			if (TR.bStopped)
			{
				TR.MostPastWhileStopped = FMath::Min(TR.MostPastWhileStopped, DLine);
			}
		}
		else if (!bOnStart && TR.CrossTime < 0.f)
		{
			TR.CrossTime = Elapsed;
		}

		for (const FTracked& O : Tracked)
		{
			const ATrafficCar* OC = O.Car.Get();
			if (OC && OC != Car && OC->IsPoolActive())
			{
				const float G = FootprintGapCm(Car, OC);
				if (G < TR.MinGapToOthersCm)
				{
					TR.MinGapToOthersCm = G;
					TR.MinGapWith = O.Name;
				}
			}
		}
	}
}

void ATrafficScenarioRunner::Finish()
{
	bFinished = true;
	FFileHelper::SaveStringToFile(Csv, *OutFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	if (bFeedMode)
	{
		FFileHelper::SaveStringToFile(TraceCsv, *OutFile.Replace(TEXT(".csv"), TEXT("_coches.csv")),
			FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		FString PerFeed;
		for (const FFeed& F : Feeds)
		{
			PerFeed += FString::Printf(TEXT(" %s: cada %.1fs generados=%d sin_sitio=%d cruzan=%d (%.0f veh/h);"), *F.Label, F.Interval,
				F.Spawned, F.Blocked, F.Entered, Elapsed > 0.f ? F.Entered * 3600.f / Elapsed : 0.f);
		}
		if (bTJunction)
		{
			UE_LOG(LogTrafficScenario, Display,
				TEXT("ESCENARIO cedasat | entradas=%d salidas=%d en %.0fs (%.0f veh/h) | max_en_cruce=%d | tiempo_con_parados_en_cruce=%.0fs | transito_medio=%.1fs |%s"),
				Entries, Exits, Elapsed, Elapsed > 0.f ? Exits * 3600.f / Elapsed : 0.f, MaxRing, RingStoppedSec,
				Exits > 0 ? SumTransitSec / Exits : 0.f, *PerFeed);
		}
		else
		UE_LOG(LogTrafficScenario, Display,
			TEXT("ESCENARIO glorietasat intervalo=%.1fs | salidas_perdidas=%d | entradas=%d salidas=%d en %.0fs (%.0f veh/h de capacidad medida) | anillo_max=%d | tiempo_con_parados_en_anillo=%.0fs | transito_medio=%.1fs |%s"),
			FeedIntervalSec, MissedExits, Entries, Exits, Elapsed, Elapsed > 0.f ? Exits * 3600.f / Elapsed : 0.f, MaxRing, RingStoppedSec,
			Exits > 0 ? SumTransitSec / Exits : 0.f, *PerFeed);
	}
	for (const FTracked& TR : Tracked)
	{
		FString Stops;
		for (float D : TR.StopLineDists)
		{
			Stops += FString::Printf(TEXT("%s%.1fm"), Stops.IsEmpty() ? TEXT("") : TEXT(" "), D / 100.f);
		}
		UE_LOG(LogTrafficScenario, Display,
			TEXT("ESCENARIO %s %s | paradas=%d [%s] (dist. a la linea; + antes, - pasada) | mas_pasado_parado=%s | permiso_t=%.1f | cruza_t=%.1f | vmin_antes_linea=%.1f | marcha_atras=%s (vmin %.1f km/h) | hueco_min=%.2fm con %s | carriles: %s"),
			*ScenarioName, *TR.Name, TR.Stops, *Stops,
			TR.MostPastWhileStopped < 1.0e6f ? *FString::Printf(TEXT("%.1fm"), TR.MostPastWhileStopped / 100.f) : TEXT("-"),
			TR.PermissionTime, TR.CrossTime, TR.MinKmhBeforeLine < 1.0e6f ? TR.MinKmhBeforeLine : -1.f,
			TR.MinKmh < -0.5f ? TEXT("SI") : TEXT("no"), TR.MinKmh,
			TR.MinGapToOthersCm < 1.0e6f ? TR.MinGapToOthersCm / 100.f : -1.f, *TR.MinGapWith,
			*FString::Join(TR.LaneHistory, TEXT(" > ")));
	}
	UE_LOG(LogTrafficScenario, Display, TEXT("ESCENARIO_FIN %s -> %s"), *ScenarioName, *OutFile);
	if (bQuit)
	{
		FPlatformMisc::RequestExit(false, TEXT("TrafficScenario"));
	}
}

// =====================================================================================
// Saturacion de la glorieta
// =====================================================================================

void ATrafficScenarioRunner::StartFeed()
{
	bFeedMode = true;
	DurationSec = 240.f;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioRate="), FeedIntervalSec);
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioDuration="), DurationSec);
	FeedIntervalSec = FMath::Max(1.f, FeedIntervalSec);
	bTJunction = ScenarioName == TEXT("cedasat");
	FeedMainIntervalSec = FeedIntervalSec;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioRateMain="), FeedMainIntervalSec);
	FeedMainIntervalSec = FMath::Max(1.f, FeedMainIntervalSec);
	// Llegadas aleatorias por defecto: con intervalos fijos los huecos de la via principal son siempre los mismos y,
	// si no llegan al hueco critico, la secundaria no cruza nunca (nada que ver con el trafico real).
	bRandomArrivals = !FParse::Param(FCommandLine::Get(), TEXT("TrafficScenarioFixedRate"));

	FString ClassPath = DefaultScenarioClass;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioClass="), ClassPath);
	FeedClass = LoadClass<ATrafficCar>(nullptr, *ClassPath);

	// Cruce en T: [0] la secundaria con ceda, [1] y [2] la principal en los dos sentidos.
	const TCHAR* RoundaboutLabels[] = { TEXT("Exterior_T_a_GlorietaO_Acceso"), TEXT("Exterior_T_a_GlorietaE_Acceso"), TEXT("Transversal_T_a_Glorieta_Acceso") };
	const TCHAR* TLabels[] = { TEXT("Transversal_Glorieta_a_T_Acceso"), TEXT("Exterior_GlorietaE_a_T_Acceso"), TEXT("Exterior_GlorietaO_a_T_Acceso") };
	for (int32 i = 0; i < 3; ++i)
	{
		FFeed F;
		F.Label = bTJunction ? TLabels[i] : RoundaboutLabels[i];
		F.Lane = FindLaneByLabel(F.Label);
		F.Interval = (bTJunction && i > 0) ? FeedMainIntervalSec : FeedIntervalSec;
		F.NextSpawn = F.Interval * i / 3.f;
		F.Rand.Initialize(1000 + i);   // semilla fija: cada prueba es repetible
		if (F.Lane.IsValid())
		{
			Feeds.Add(F);
		}
	}
	// Proporcion de giros a la izquierda en la secundaria (para medir la capacidad de cada giro por separado). Sin el
	// parametro se queda la del nivel (a partes iguales).
	float MinorLeftShare = -1.f;
	if (bTJunction && FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioMinorLeft="), MinorLeftShare) &&
		Feeds.Num() > 0 && Feeds[0].Label == TLabels[0])
	{
		MinorLeftShare = FMath::Clamp(MinorLeftShare, 0.f, 1.f);
		ASplineRoad* Minor = Feeds[0].Lane.Get();
		if (Minor && Minor->Spline)
		{
			const FVector D0 = Minor->Spline->GetDirectionAtDistanceAlongSpline(Minor->Spline->GetSplineLength(), ESplineCoordinateSpace::World).GetSafeNormal2D();
			Minor->NextRoadWeights.Reset();
			FString Desc;
			for (ASplineRoad* N : Minor->NextRoads)
			{
				float W = 0.f;
				if (N && N->Spline)
				{
					const FVector D2 = N->Spline->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World).GetSafeNormal2D();
					const bool bLeft = FVector::CrossProduct(D0, D2).Z < 0.f; // Z positivo: gira a la derecha
					W = bLeft ? MinorLeftShare : 1.f - MinorLeftShare;
					Desc += FString::Printf(TEXT(" %s(%s)=%.2f"), *N->GetName(), bLeft ? TEXT("izquierda") : TEXT("derecha"), W);
				}
				Minor->NextRoadWeights.Add(W);
			}
			UE_LOG(LogTrafficScenario, Display, TEXT("ESCENARIO cedasat: giros de la secundaria%s"), *Desc);
		}
	}
	Csv = bTJunction
		? FString(TEXT("t,en_cruce,parados_en_cruce,cola_secundaria,cola_E,cola_O,entradas,salidas,detalle_parados_en_cruce") LINE_TERMINATOR)
		: FString(TEXT("t,anillo,parados_anillo,cola_O,cola_E,cola_N,entradas,salidas,detalle_parados_anillo") LINE_TERMINATOR);
	bSpawned = true;
	if (bTJunction)
	{
		UE_LOG(LogTrafficScenario, Display, TEXT("ESCENARIO cedasat: secundaria (ceda) un coche cada %.1f s, principal un coche cada %.1f s por sentido, %.0f s, llegadas %s"),
			FeedIntervalSec, FeedMainIntervalSec, DurationSec, bRandomArrivals ? TEXT("aleatorias") : TEXT("fijas"));
	}
	else
	{
		UE_LOG(LogTrafficScenario, Display, TEXT("ESCENARIO glorietasat: %d accesos, un coche cada %.1f s por acceso, %.0f s, llegadas %s"), Feeds.Num(), FeedIntervalSec, DurationSec,
			bRandomArrivals ? TEXT("aleatorias") : TEXT("fijas"));
	}
}

ATrafficCar* ATrafficScenarioRunner::GetFeedCar(ASplineRoad* Lane, float SAt)
{
	ATrafficCar* Car = nullptr;
	while (FeedFree.Num() > 0 && !Car)
	{
		Car = FeedFree.Pop().Get();
	}
	if (Car)
	{
		Car->ActivateFromPool(Lane, SAt, nullptr);
		return Car;
	}
	if (!FeedClass)
	{
		return nullptr;
	}
	const FTransform T(Lane->Spline->GetRotationAtDistanceAlongSpline(SAt, ESplineCoordinateSpace::World),
		Lane->Spline->GetLocationAtDistanceAlongSpline(SAt, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));
	Car = GetWorld()->SpawnActorDeferred<ATrafficCar>(FeedClass, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Car)
	{
		return nullptr;
	}
	Car->bUsePooling = true;
	Car->bAutoActivateOnBeginPlay = false;
	Car->FinishSpawning(T);
	Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Road);
	// Escenarios de saturacion: salida aleatoria (giros a izquierda y derecha en el cruce en T).
	Car->bRandomizeNextRoad = true;
	Car->ActivateFromPool(Lane, SAt, nullptr);
	return Car;
}

void ATrafficScenarioRunner::FeedTick()
{
	UTrafficVehicleRegistrySubsystem* Registry = UTrafficVehicleRegistrySubsystem::Get(this);

	// Alimentar: un coche por acceso cada FeedIntervalSec, si el principio del acceso esta libre.
	for (int32 FeedIdx = 0; FeedIdx < Feeds.Num(); ++FeedIdx)
	{
		FFeed& F = Feeds[FeedIdx];
		ASplineRoad* Lane = F.Lane.Get();
		if (!Lane || !Lane->Spline || Elapsed < F.NextSpawn)
		{
			continue;
		}
		F.NextSpawn += NextFeedHeadway(F);
		const float SAt = 400.f;
		const FVector P = Lane->Spline->GetLocationAtDistanceAlongSpline(SAt, ESplineCoordinateSpace::World);
		TArray<ATrafficCar*> Near;
		if (Registry)
		{
			Registry->QueryCarsInRadius(P, 1200.f, Near);
		}
		if (Near.Num() > 0)
		{
			++F.Blocked;   // la cola llega al principio del acceso
			continue;
		}
		if (ATrafficCar* Car = GetFeedCar(Lane, SAt))
		{
			if (F.Spawned == 0)
			{
				UE_LOG(LogTrafficScenario, Display, TEXT("PARAM %s s0=%.0f T=%.2f T_50kmh=%.2f a=%.0f b=%.0f factor=%.2f MinGap=%.0f L=%.0f headroom=%.1f"),
					*Car->GetName(), Car->IDM_MinGapCm, Car->IDM_DesiredTimeHeadwaySec, Car->GetUrbanAdjustedTimeHeadwaySec(50.f), Car->IDM_MaxAccelCmps2,
					Car->IDM_ComfortableDecelCmps2, Car->DriverHeadwayFactor, Car->MinGapCm, Car->VehicleLengthCm, Car->HeadroomKmh);
			}
			++F.Spawned;
			FeedOrigin.Add(Car, FeedIdx);
			FeedActive.Add(Car);
			FeedSpawnTime.Add(Car, Elapsed);
		}
	}

	// Entradas al anillo y retirada al salir de la glorieta.
	for (int32 i = FeedActive.Num() - 1; i >= 0; --i)
	{
		ATrafficCar* Car = FeedActive[i].Get();
		if (!Car || !Car->IsPoolActive())
		{
			FeedActive.RemoveAtSwap(i);
			continue;
		}
		const ASplineRoad* Lane = Car->SplineActor;

		// Salida perdida: la distancia a la salida elegida pasa de pequena a casi una vuelta sin haber salido.
		if (Lane && Lane->bIsRoundaboutRing)
		{
			float DistToExit = -1.f, ExitS = -1.f;
			if (Car->DebugRoundaboutDistanceToExit(DistToExit, ExitS))
			{
				const float* Prev = FeedPrevDistToExit.Find(Car);
				if (Prev && *Prev < 600.f && DistToExit > *Prev + 3000.f)
				{
					++MissedExits;
					FVector ExitPoint = FVector::ZeroVector;
					if (Lane->Spline && ExitS >= 0.f)
					{
						ExitPoint = Lane->Spline->GetLocationAtDistanceAlongSpline(ExitS, ESplineCoordinateSpace::World);
					}
					const ATrafficRoundaboutController* RB = Car->ActiveRoundaboutController;
					UE_LOG(LogTrafficScenario, Display,
						TEXT("SALIDA_PERDIDA %s salida=%s kmh=%.1f dist_ant=%.0f dist_fisica_al_punto=%.0f bloqueada=%d reserva=%d estado=%d"),
						*Car->GetName(), *GetNameSafe(Car->DesiredRoundaboutExitRoad), Car->GetForwardSpeedKmh(), *Prev,
						ExitS >= 0.f ? FVector::Dist2D(Car->GetActorLocation(), ExitPoint) : -1.f, Car->DebugIsRoundaboutExitBlocked() ? 1 : 0,
						RB && Car->DesiredRoundaboutExitRoad ? (int32)RB->HasExitReservation(Car, Car->DesiredRoundaboutExitRoad) : -1,
						(int32)Car->RoundaboutDriveState);
				}
				FeedPrevDistToExit.Add(Car, DistToExit);
			}
		}

		// Entrada: al anillo (glorieta) o fuera del acceso (cruce en T).
		const bool bEnteredNow = bTJunction
			? (Lane && !Lane->bIsIntersectionApproach)
			: (Lane && Lane->bIsRoundaboutRing);
		if (bEnteredNow && !FeedEnteredRing.Contains(Car))
		{
			FeedEnteredRing.Add(Car);
			++Entries;
			if (const int32* Origin = FeedOrigin.Find(Car))
			{
				if (Feeds.IsValidIndex(*Origin))
				{
					++Feeds[*Origin].Entered;
				}
			}
		}
		// Salida: fuera del anillo, o en el cruce en T a 25 m por la salida (antes ocupa la caja fisicamente).
		bool bLeft = false;
		if (FeedEnteredRing.Contains(Car) && Lane)
		{
			if (bTJunction)
			{
				bLeft = !Lane->bIsIntersectionApproach && Lane->Spline &&
					Car->GetCachedDistanceAlongSpline(Lane->Spline) > FMath::Min(2500.f, Lane->Spline->GetSplineLength() - 300.f);
			}
			else
			{
				bLeft = !Lane->bIsRoundaboutRing && !Lane->bIsRoundaboutApproach;
			}
		}
		if (bLeft)
		{
			++Exits;
			if (const float* T0 = FeedSpawnTime.Find(Car))
			{
				SumTransitSec += Elapsed - *T0;
			}
			FeedSpawnTime.Remove(Car);
			FeedEnteredRing.Remove(Car);
			// Los coches se reutilizan: sin esto la distancia a la salida de la vida anterior daba salidas perdidas falsas.
			FeedPrevDistToExit.Remove(Car);
			FeedOrigin.Remove(Car);
			Car->DeactivateToPool();
			FeedFree.Add(Car);
			FeedActive.RemoveAtSwap(i);
		}
	}
}

void ATrafficScenarioRunner::FeedTrace()
{
	if (TraceCsv.IsEmpty())
	{
		TraceCsv = TEXT("t,coche,zona,carril,s_cm,x,y,kmh,objetivo_kmh,acel,freno,marcha,limita,permiso,est_glorieta,lider,hueco_lider_cm,sensor_por,sensor_hueco_cm,lim_lider,lim_sensor,lim_glorieta,dist_salida_cm,est_cruce,dist_linea_cm,lim_cruce,origen,bloqueo,luz_freno,intermitente,decision,vel_lim,hueco_f,reaccion_s,T_f,acel_idm") LINE_TERMINATOR;
	}
	for (const TWeakObjectPtr<ATrafficCar>& W : FeedActive)
	{
		ATrafficCar* Car = W.Get();
		const ASplineRoad* Lane = Car ? Car->SplineActor : nullptr;
		if (!Car || !Lane || !Lane->Spline)
		{
			continue;
		}
		// A acceso, R anillo, I dentro del cruce en T, X fuera.
		const TCHAR* Zone = Lane->bIsRoundaboutRing ? TEXT("R")
			: ((Lane->bIsRoundaboutApproach || Lane->bIsIntersectionApproach) ? TEXT("A")
			: (bTJunction && IsInFeedConflictZone(Car) ? TEXT("I") : TEXT("X")));
		const FTrafficCarDiagnostics& D = Car->GetDiagnostics();
		UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(Car->GetVehicleMovementComponent());
		int32 Permission = -1;
		if (Lane->bIsRoundaboutApproach && Lane->RoundaboutController)
		{
			Permission = Lane->RoundaboutController->HasEnterPermission(Car) ? 1 : 0;
		}
		else if (Lane->bIsIntersectionApproach && Lane->IntersectionController)
		{
			Permission = Lane->IntersectionController->HasEnterPermission(Car) ? 1 : 0;
		}
		float DistToExit = -1.f, ExitS = -1.f;
		Car->DebugRoundaboutDistanceToExit(DistToExit, ExitS);
		float DistEndUnused = -1.f;
		const float DLine = DistToLineCm(Car, Lane, DistEndUnused);
		const int32* Origin = FeedOrigin.Find(Car);
		const FString Block = (Lane->bIsIntersectionApproach && Lane->IntersectionController)
			? Lane->IntersectionController->GetSignedBlockReason(Car) : FString();
		const UTrafficVehicleLightsComponent* Lights = Car->FindComponentByClass<UTrafficVehicleLightsComponent>();
		const int32 BrakeLight = Lights ? (Lights->IsBrakeLightOn() ? 1 : 0) : -1;
		const int32 Indicator = Lights ? Lights->GetIndicatorState() : -9;
		TraceCsv += FString::Printf(TEXT("%.1f,%s,%s,%s,%.0f,%.0f,%.0f,%.1f,%.1f,%.2f,%.2f,%d,%s,%d,%d,%s,%.0f,%s,%.0f,%.1f,%.1f,%.1f,%.0f,%d,%.0f,%.1f,%d,%s,%d,%d,%.2f,%.3f,%.3f,%.2f,%.2f,%.2f") LINE_TERMINATOR,
			Elapsed, *Car->GetName().Replace(TEXT("BP_TrafficCar_"), TEXT("")), Zone, *Lane->GetName(),
			Car->GetCachedDistanceAlongSpline(Lane->Spline), Car->GetActorLocation().X, Car->GetActorLocation().Y,
			Car->GetForwardSpeedKmh(), D.TargetKmh, MC ? MC->GetThrottleInput() : 0.f, MC ? MC->GetBrakeInput() : 0.f,
			MC ? MC->GetCurrentGear() : 0, *LimitingTerm(Car), Permission, (int32)Car->RoundaboutDriveState,
			*GetNameSafe(Car->VehicleLeader).Replace(TEXT("BP_TrafficCar_"), TEXT("")), D.bHasLeader ? D.LeaderGapCm : -1.f,
			*D.SensorBlocker.Replace(TEXT("BP_TrafficCar_"), TEXT("")), D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f,
			FMath::Min(D.FollowKmh, 999.f), FMath::Min(D.SensorKmh, 999.f), FMath::Min(D.RoundaboutKmh, 999.f), DistToExit,
			(int32)Car->IntersectionDriveState, DLine < 1.0e6f ? DLine : -99999.f, FMath::Min(D.IntersectionKmh, 999.f), Origin ? *Origin : -1, *Block, BrakeLight, Indicator,
			Car->GetDriverDecisiveness(), Car->GetDriverSpeedVsLimit(), Car->GetDriverGapFactor(), Car->GetDriverStartReactionSec(),
			Car->DriverHeadwayFactor, Car->IDM_MaxAccelCmps2);
	}
}

float ATrafficScenarioRunner::NextFeedHeadway(FFeed& F) const
{
	if (!bRandomArrivals)
	{
		return F.Interval;
	}
	const float HMin = FMath::Min(1.5f, F.Interval * 0.5f);
	const float U = FMath::Max(1.0e-4f, F.Rand.FRand());
	return HMin + (F.Interval - HMin) * -FMath::Loge(U);
}

bool ATrafficScenarioRunner::IsInFeedConflictZone(const ATrafficCar* C) const
{
	const ASplineRoad* L = C ? C->SplineActor : nullptr;
	if (!L)
	{
		return false;
	}
	if (!bTJunction)
	{
		return L->bIsRoundaboutRing;
	}
	return !L->bIsIntersectionApproach && L->Spline &&
		FeedEnteredRing.Contains(TWeakObjectPtr<ATrafficCar>(const_cast<ATrafficCar*>(C))) &&
		C->GetCachedDistanceAlongSpline(L->Spline) < 1500.f;
}

void ATrafficScenarioRunner::SatSnapshot()
{
	int32 Ring = 0, RingStopped = 0;
	TMap<FString, int32> Queue;
	FString Detail;
	for (const TWeakObjectPtr<ATrafficCar>& W : FeedActive)
	{
		const ATrafficCar* C = W.Get();
		if (!C || !C->SplineActor)
		{
			continue;
		}
		const ASplineRoad* L = C->SplineActor;
		if (IsInFeedConflictZone(C))
		{
			++Ring;
			if (FMath::Abs(C->GetForwardSpeedKmh()) < 1.f)
			{
				++RingStopped;
				const FTrafficCarDiagnostics& D = C->GetDiagnostics();
				UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(C->GetVehicleMovementComponent());
				Detail += FString::Printf(TEXT("%s[%s|%s|obj=%.1f|seg=%.1f|sens=%.1f|acel=%.2f|freno=%.2f|marcha=%d|mano=%d|salidaBloq=%d|lider=%s@%.0f|sensor=%s@%.0f|estado=%d] "),
					*C->GetName(), *TrafficClassifyStoppedCar(C), *LimitingTerm(C), D.TargetKmh, FMath::Min(D.FollowKmh, 999.f),
					FMath::Min(D.SensorKmh, 999.f), MC ? MC->GetThrottleInput() : -1.f,
					MC ? MC->GetBrakeInput() : -1.f, MC ? MC->GetCurrentGear() : -9, MC ? (int32)MC->GetHandbrakeInput() : -1,
					C->DebugIsRoundaboutExitBlocked() ? 1 : 0,
					*GetNameSafe(C->VehicleLeader), D.LeaderGapCm, *D.SensorBlocker, D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f,
					bTJunction ? (int32)C->IntersectionDriveState : (int32)C->RoundaboutDriveState);
			}
		}
		else if (L->bIsRoundaboutApproach || L->bIsIntersectionApproach)
		{
#if WITH_EDITOR
			Queue.FindOrAdd(L->GetActorLabel())++;
#else
			Queue.FindOrAdd(L->GetName())++;
#endif
		}
	}
	MaxRing = FMath::Max(MaxRing, Ring);
	if (bTJunction)
	{
		const int32 QS = Queue.FindRef(TEXT("Transversal_Glorieta_a_T_Acceso"));
		const int32 QE = Queue.FindRef(TEXT("Exterior_GlorietaE_a_T_Acceso"));
		const int32 QO = Queue.FindRef(TEXT("Exterior_GlorietaO_a_T_Acceso"));
		Csv += FString::Printf(TEXT("%.0f,%d,%d,%d,%d,%d,%d,%d,%s") LINE_TERMINATOR, Elapsed, Ring, RingStopped, QS, QE, QO, Entries, Exits, *Detail);
		if (FMath::RoundToInt(Elapsed) % 10 == 0)
		{
			UE_LOG(LogTrafficScenario, Display, TEXT("SAT t=%.0f en_cruce=%d parados_en_cruce=%d cola sec/E/O=%d/%d/%d entradas=%d salidas=%d %s"),
				Elapsed, Ring, RingStopped, QS, QE, QO, Entries, Exits, *Detail.Left(600));
		}
		return;
	}
	const int32 QO = Queue.FindRef(TEXT("Exterior_T_a_GlorietaO_Acceso"));
	const int32 QE = Queue.FindRef(TEXT("Exterior_T_a_GlorietaE_Acceso"));
	const int32 QN = Queue.FindRef(TEXT("Transversal_T_a_Glorieta_Acceso"));
	Csv += FString::Printf(TEXT("%.0f,%d,%d,%d,%d,%d,%d,%d,%s") LINE_TERMINATOR, Elapsed, Ring, RingStopped, QO, QE, QN, Entries, Exits, *Detail);
	if (FMath::RoundToInt(Elapsed) % 10 == 0)
	{
		UE_LOG(LogTrafficScenario, Display, TEXT("SAT t=%.0f anillo=%d parados_anillo=%d cola O/E/N=%d/%d/%d entradas=%d salidas=%d %s"),
			Elapsed, Ring, RingStopped, QO, QE, QN, Entries, Exits, *Detail.Left(600));
	}
}
