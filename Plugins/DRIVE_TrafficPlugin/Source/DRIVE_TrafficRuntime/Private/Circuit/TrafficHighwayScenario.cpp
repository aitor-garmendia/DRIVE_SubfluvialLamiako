#include "Circuit/TrafficHighwayScenario.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"
#include "Components/TrafficVehicleLightsComponent.h"
#include "Subsystems/TrafficVehicleRegistrySubsystem.h"
#include "ChaosVehicleMovementComponent.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/Pawn.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Misc/FileHelper.h"
#include "Misc/DateTime.h"
#include "HAL/PlatformMisc.h"
#include "Objects/TrafficTunnelZone.h"
#include "Components/BoxComponent.h"
#include "Components/TrafficTrailerComponent.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/StaticMesh.h"
#include "Engine/SkeletalMesh.h"
#include "Components/SkeletalMeshComponent.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "HAL/PlatformMemory.h"
#include "Engine/Engine.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficHighway, Log, All);

namespace
{
	const TCHAR* ClassPath(const TCHAR* Name)
	{
		static TMap<FString, FString> Cache;
		FString& P = Cache.FindOrAdd(Name);
		if (P.IsEmpty())
		{
			P = FString::Printf(TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_%s.BP_TrafficCar_%s_C"), Name, Name);
		}
		return *P;
	}

	float Kmh(float Cmps) { return Cmps * 0.036f; }
}

ATrafficHighwayScenario::ATrafficHighwayScenario()
{
	PrimaryActorTick.bCanEverTick = true;
}

FString ATrafficHighwayScenario::LaneLabel(const ASplineRoad* Lane)
{
	if (!Lane)
	{
		return TEXT("-");
	}
#if WITH_EDITOR
	return Lane->GetActorLabel();
#else
	return Lane->GetName();
#endif
}

ASplineRoad* ATrafficHighwayScenario::FindLane(const FString& Label) const
{
	for (TActorIterator<ASplineRoad> It(GetWorld()); It; ++It)
	{
		if (LaneLabel(*It) == Label)
		{
			return *It;
		}
	}
	UE_LOG(LogTrafficHighway, Error, TEXT("AUTOVIA no existe el carril %s (hay que abrir AutoviaES)"), *Label);
	return nullptr;
}

void ATrafficHighwayScenario::BeginPlay()
{
	Super::BeginPlay();
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenario="), ScenarioName);
	bQuiet = FParse::Param(FCommandLine::Get(), TEXT("TrafficScenarioQuiet"));
	Rand.Initialize(12345);
	for (const TCHAR* N : { TEXT("SeatLeon"), TEXT("NissanQashqai"), TEXT("AudiRS4"), TEXT("VWGolfGTI"), TEXT("VWCaddy") })
	{
		if (UClass* C = LoadClass<ATrafficCar>(nullptr, ClassPath(N)))
		{
			Classes.Add(C);
		}
	}
	const FString Stamp = FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S"));
	OutBase = FPaths::ProjectSavedDir() / TEXT("TrafficScenarios") / (ScenarioName + TEXT("_") + Stamp);
	TraceCsv = TEXT("t,coche,rol,carril,s_cm,x,y,kmh,objetivo_kmh,acel,freno,marcha,limita,lider,hueco_lider_cm,cc_estado,cc_destino,cc_progreso,intermitente,sensor_por,sensor_hueco_cm,vel_lim,decision,curva_kmh,libre_kmh,seguir_kmh,sensor_kmh,obstaculo_kmh,fincarril_kmh,cruce_kmh,radio_giro_m,desvio_cm,volante\n");
	ChangesCsv = TEXT("t_inicio,coche,rol,de,a,duracion_s,intermitente_antes_s,kmh\n");
}

ATrafficCar* ATrafficHighwayScenario::SpawnCar(const FString& LaneLabelStr, float SCm, float SpeedKmh, const FString& CarRole, float MaxKmh, bool bNoLaneChange)
{
	return SpawnCarOn(FindLane(LaneLabelStr), SCm, SpeedKmh, CarRole, MaxKmh, bNoLaneChange);
}

ATrafficCar* ATrafficHighwayScenario::SpawnCarOn(ASplineRoad* Lane, float SCm, float SpeedKmh, const FString& CarRole, float MaxKmh, bool bNoLaneChange)
{
	if (!Lane || !Lane->Spline || Classes.Num() == 0)
	{
		return nullptr;
	}
	UClass* Cls = Classes[Rand.RandRange(0, Classes.Num() - 1)];
	if (CarRole == TEXT("lento"))
	{
		Cls = LoadClass<ATrafficCar>(nullptr, ClassPath(TEXT("VWCaddy")));
	}
	else if (CarRole == TEXT("camion"))
	{
		// Diagnostico: -TrafficTruckClass=SeatLeon pone otro vehiculo en el papel del camion.
		FString TruckName = TEXT("ScaniaS730");
		FParse::Value(FCommandLine::Get(), TEXT("TrafficTruckClass="), TruckName);
		Cls = LoadClass<ATrafficCar>(nullptr, ClassPath(*TruckName));
	}
	else if (CarRole == TEXT("rapido") || CarRole == TEXT("solo"))
	{
		Cls = LoadClass<ATrafficCar>(nullptr, ClassPath(TEXT("SeatLeon")));
	}
	if (!Cls)
	{
		return nullptr;
	}
	const float Len = Lane->Spline->GetSplineLength();
	SCm = FMath::Clamp(SCm, 200.f, Len - 200.f);
	const FTransform T(Lane->Spline->GetRotationAtDistanceAlongSpline(SCm, ESplineCoordinateSpace::World),
		Lane->Spline->GetLocationAtDistanceAlongSpline(SCm, ESplineCoordinateSpace::World) + FVector(0, 0, 50.f));
	ATrafficCar* Car = GetWorld()->SpawnActorDeferred<ATrafficCar>(Cls, T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
	if (!Car)
	{
		return nullptr;
	}
	Car->bUsePooling = true;
	Car->bAutoActivateOnBeginPlay = false;
	Car->FinishSpawning(T);
	Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Highway);
	Car->ActivateFromPool(Lane, SCm, nullptr);
	if (MaxKmh > 0.f)
	{
		Car->MaxSpeedKmh = MaxKmh;
	}
	if (bNoLaneChange)
	{
		Car->bEnableLaneChange = false;
	}
	Car->SetInitialForwardSpeed(SpeedKmh / 0.036f);
	if (Cars.Num() < 3)
	{
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA coche %s: MaxSpeedKmh %.0f, SpeedLimitKmh %.0f, perfil autovia max %.0f (aleatorio %.0f-%.0f), limite del carril %.0f"),
			*Car->GetClass()->GetName(), Car->MaxSpeedKmh, Car->SpeedLimitKmh, Car->HighwaySpeedProfile.MaxSpeedKmh,
			Car->HighwaySpeedProfile.RandomMinSpeedKmh, Car->HighwaySpeedProfile.RandomMaxSpeedKmh, Lane->LaneSpeedLimitKmh);
	}

	FCarInfo Info;
	Info.Car = Car;
	Info.Role = CarRole;
	Info.Name = FString::Printf(TEXT("%s%d"), *CarRole, Cars.Num());
	Info.SpawnTime = Elapsed;
	Cars.Add(Info);
	return Car;
}

void ATrafficHighwayScenario::Setup()
{
	bSetup = true;
	const FString& S = ScenarioName;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioDuration="), DurationSec);

	if (S == TEXT("avlibre"))
	{
		for (const TCHAR* L : { TEXT("Izq"), TEXT("Cen"), TEXT("Der") })
		{
			SpawnCar(FString::Printf(TEXT("Autovia_%s_Resto"), L), 20000.f, 100.f, TEXT("libre"));
			SpawnCar(FString::Printf(TEXT("Autovia_%s_Resto"), L), 60000.f, 100.f, TEXT("libre"));
		}
		DurationSec = FMath::Max(DurationSec, 60.f);
	}
	else if (S == TEXT("avadelanta"))
	{
		// Furgoneta limitada a 80 km/h en el carril derecho y un coche rapido 250 m detras.
		SpawnCar(TEXT("Autovia_Der_Resto"), 40000.f, 80.f, TEXT("lento"), 80.f, true);
		SpawnCar(TEXT("Autovia_Der_Resto"), 15000.f, 110.f, TEXT("rapido"));
		DurationSec = FMath::Max(DurationSec, 70.f);
	}
	else if (S == TEXT("avcamion"))
	{
		// Dos camiones con remolque por el carril derecho y cinco coches mas rapidos por detras.
		SpawnCar(TEXT("Autovia_Der_Resto"), 40000.f, 80.f, TEXT("camion"), 88.f, true);
		SpawnCar(TEXT("Autovia_Der_Resto"), 48000.f, 80.f, TEXT("camion"), 80.f, true);
		for (int32 i = 0; i < 5; ++i)
		{
			SpawnCar(TEXT("Autovia_Der_Resto"), 30000.f - 4500.f * i, 110.f, TEXT("detras"));
		}
		DurationSec = FMath::Max(DurationSec, 80.f);
	}
	else if (S == TEXT("avderecha"))
	{
		SpawnCar(TEXT("Autovia_Izq_Resto"), 20000.f, 110.f, TEXT("solo"));
		DurationSec = FMath::Max(DurationSec, 45.f);
	}
	else if (S == TEXT("avnoderecha"))
	{
		// Coche a 100 km/h que no se aparta del carril izquierdo y otro rapido detras con los otros dos carriles libres.
		SpawnCar(TEXT("Autovia_Izq_Resto"), 40000.f, 100.f, TEXT("lento"), 100.f, true);
		SpawnCar(TEXT("Autovia_Izq_Resto"), 15000.f, 115.f, TEXT("rapido"));
		DurationSec = FMath::Max(DurationSec, 70.f);
	}
	else if (S == TEXT("avincorpora"))
	{
		float RateMain = 2.6f, RateRamp = 10.f;
		FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioRateMain="), RateMain);
		FParse::Value(FCommandLine::Get(), TEXT("TrafficScenarioRate="), RateRamp);
		struct FDef { const TCHAR* Lane; float Factor; float Kmh; };
		for (const FDef& D : { FDef{ TEXT("Autovia_Der_Resto"), 1.f, 100.f }, FDef{ TEXT("Autovia_Cen_Resto"), 1.6f, 110.f }, FDef{ TEXT("Autovia_Izq_Resto"), 3.f, 115.f } })
		{
			if (ASplineRoad* L = FindLane(D.Lane))
			{
				FFeed F;
				F.Lane = L;
				F.S = L->Spline->GetSplineLength() - 120000.f;
				F.IntervalSec = RateMain * D.Factor;
				F.SpeedKmh = D.Kmh;
				F.Role = TEXT("via");
				Feeds.Add(F);
			}
		}
		if (ASplineRoad* L = FindLane(TEXT("Via_Servicio")))
		{
			FFeed F;
			F.Lane = L;
			F.S = 500.f;
			F.IntervalSec = RateRamp;
			F.NextTime = 5.f;
			F.SpeedKmh = 50.f;
			F.Role = TEXT("entra");
			Feeds.Add(F);
		}
		DurationSec = FMath::Max(DurationSec, 240.f);
	}
	else if (S == TEXT("avrender"))
	{
		SetupRenderBench();
		DurationSec = 1000.f; // la termina RenderBenchTick
	}
	else if (S == TEXT("avsat") || S == TEXT("avtunel"))
	{
		// Anillo: N coches repartidos por los 3 carriles (en todos los tramos), ya en marcha.
		int32 N = S == TEXT("avtunel") ? 45 : 90;
		if (S == TEXT("avtunel"))
		{
			SetupTestTunnel();
		}
		FParse::Value(FCommandLine::Get(), TEXT("TrafficCars="), N);
		TArray<ASplineRoad*> Ring;
		for (const TCHAR* L : { TEXT("Izq"), TEXT("Cen"), TEXT("Der") })
		{
			for (const TCHAR* Sg : { TEXT("Deceleracion"), TEXT("Centro"), TEXT("Aceleracion"), TEXT("Resto") })
			{
				if (ASplineRoad* R = FindLane(FString::Printf(TEXT("Autovia_%s_%s"), L, Sg)))
				{
					Ring.Add(R);
				}
			}
		}
		double Total = 0.0;
		for (ASplineRoad* R : Ring) { Total += R->Spline->GetSplineLength(); }
		const double Step = Total / FMath::Max(1, N);
		double Acc = Step * 0.5;
		for (ASplineRoad* R : Ring)
		{
			const double Len = R->Spline->GetSplineLength();
			while (Acc < Len - 300.0)
			{
				SpawnCarOn(R, (float)Acc, 90.f, TEXT("via"), 0.f, false);
				Acc += Step;
			}
			Acc -= Len;
		}
		DurationSec = FMath::Max(DurationSec, 300.f);
	}
	else
	{
		UE_LOG(LogTrafficHighway, Error, TEXT("AUTOVIA escenario desconocido: %s"), *S);
	}

	// Detectores: en el tramo central (entre la salida y la entrada) y despues de la entrada.
	if (S == TEXT("avsat") || S == TEXT("avincorpora"))
	{
		for (const TCHAR* L : { TEXT("Izq"), TEXT("Cen"), TEXT("Der") })
		{
			for (const TCHAR* Sg : { TEXT("Centro"), TEXT("Resto") })
			{
				if (ASplineRoad* R = FindLane(FString::Printf(TEXT("Autovia_%s_%s"), L, Sg)))
				{
					FDetector D;
					D.Lane = R;
					D.S = 20000.f;
					Detectors.Add(D);
				}
			}
		}
	}
	UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA %s: %d coches, %d alimentaciones, %.0f s"), *S, Cars.Num(), Feeds.Num(), DurationSec);
}

void ATrafficHighwayScenario::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (bFinished)
	{
		return;
	}
	Elapsed += DeltaTime;
	if (!bSetup)
	{
		if (Elapsed > 0.5f)
		{
			Elapsed = 0.f;
			Setup();
		}
		return;
	}
	FeedTick();
	if (!bQuiet)
	{
		LaneChangeTick();
		DetectorTick();
	}
	CameraTick();
	TunnelTick();
	RenderBenchTick(DeltaTime);
	TraceTimer -= DeltaTime;
	if (TraceTimer <= 0.f && !bQuiet)
	{
		TraceTimer = 0.2f;
		TraceTick();
		OvertakeTick();
	}
	if (Elapsed >= DurationSec)
	{
		Finish();
	}
}

void ATrafficHighwayScenario::FeedTick()
{
	for (FFeed& F : Feeds)
	{
		if (Elapsed < F.NextTime || !F.Lane)
		{
			continue;
		}
		// Sitio libre en el punto de alimentacion (60 m por delante y por detras).
		bool bFree = true;
		for (const FCarInfo& I : Cars)
		{
			const ATrafficCar* C = I.Car.Get();
			if (C && !C->IsHidden() && C->SplineActor == F.Lane && FMath::Abs(C->GetCachedDistanceAlongSpline(F.Lane->Spline) - F.S) < 6000.f)
			{
				bFree = false;
				break;
			}
		}
		if (!bFree)
		{
			F.NextTime = Elapsed + 0.3f;
			continue;
		}
		SpawnCarOn(F.Lane, F.S, F.SpeedKmh, F.Role, 0.f, false);
		// Llegadas algo irregulares (+-35 %).
		F.NextTime = Elapsed + F.IntervalSec * Rand.FRandRange(0.65f, 1.35f);
	}
	// Retirada (avincorpora): pasada la zona de la entrada.
	if (Feeds.Num() > 0)
	{
		for (FCarInfo& I : Cars)
		{
			ATrafficCar* C = I.Car.Get();
			if (C && !C->IsHidden() && C->SplineActor && LaneLabel(C->SplineActor).EndsWith(TEXT("_Resto")))
			{
				const float S = C->GetCachedDistanceAlongSpline(C->SplineActor->Spline);
				if (S > 50000.f && S < 150000.f)
				{
					C->DeactivateToPool();
					I.Car = nullptr;
				}
			}
		}
	}
}

void ATrafficHighwayScenario::LaneChangeTick()
{
	for (FCarInfo& I : Cars)
	{
		ATrafficCar* C = I.Car.Get();
		if (!C || C->IsHidden())
		{
			continue;
		}
		// Intermitente (para medir cuanto avisa antes de empezar a cambiar de carril).
		const UTrafficVehicleLightsComponent* Lights = C->FindComponentByClass<UTrafficVehicleLightsComponent>();
		const int32 Ind = Lights ? Lights->GetIndicatorState() : 0;
		if ((Ind == -1 || Ind == 1) && Ind != I.IndicatorSide)
		{
			I.IndicatorSince = Elapsed;
		}
		I.IndicatorSide = (Ind == -1 || Ind == 1) ? Ind : 0;

		const bool bChanging = C->LaneChangeState == ELaneChangeState::Changing;
		if (bChanging && !I.bChanging)
		{
			I.bChanging = true;
			I.ChangeStart = Elapsed;
			I.ChangeFrom = LaneLabel(C->SplineActor);
			I.ChangeTo = LaneLabel(C->PendingTargetLane);
			I.LastIndicatorOnSec = (I.IndicatorSide != 0 && I.IndicatorSince >= 0.f) ? Elapsed - I.IndicatorSince : 0.f;
			// Incorporacion desde el carril de aceleracion.
			if (I.ChangeFrom == TEXT("Entrada_Aceleracion") && C->SplineActor && C->SplineActor->Spline)
			{
				++Merges;
				MergeDistM.Add(C->GetCachedDistanceAlongSpline(C->SplineActor->Spline) / 100.f);
				MergeKmh.Add(C->GetForwardSpeedKmh());
			}
		}
		else if (!bChanging && I.bChanging)
		{
			I.bChanging = false;
			++I.LaneChanges;
			ChangesCsv += FString::Printf(TEXT("%.2f,%s,%s,%s,%s,%.2f,%.2f,%.1f\n"), I.ChangeStart, *I.Name, *I.Role, *I.ChangeFrom, *I.ChangeTo,
				Elapsed - I.ChangeStart, I.LastIndicatorOnSec, C->GetForwardSpeedKmh());
		}
	}
}

void ATrafficHighwayScenario::DetectorTick()
{
	if (Detectors.Num() == 0)
	{
		return;
	}
	for (FDetector& D : Detectors)
	{
		for (const FCarInfo& I : Cars)
		{
			const ATrafficCar* C = I.Car.Get();
			if (!C || C->IsHidden() || C->SplineActor != D.Lane)
			{
				continue;
			}
			const float S = C->GetCachedDistanceAlongSpline(D.Lane->Spline);
			const float* Prev = D.PrevS.Find(C);
			if (Prev && *Prev < D.S && S >= D.S && Elapsed >= DetectorStart)
			{
				++D.Count;
				D.SumKmh += C->GetForwardSpeedKmh();
				if (D.LastPassTime >= 0.f)
				{
					D.Headways.Add(Elapsed - D.LastPassTime);
				}
				D.LastPassTime = Elapsed;
			}
			D.PrevS.Add(C, S);
		}
	}
}

void ATrafficHighwayScenario::OvertakeTick()
{
	// Solo en los escenarios pequenos (pocos coches): quien adelanta a quien y por que lado.
	if (Cars.Num() > 8)
	{
		return;
	}
	for (const FCarInfo& A : Cars)
	{
		for (const FCarInfo& B : Cars)
		{
			const ATrafficCar* CA = A.Car.Get();
			const ATrafficCar* CB = B.Car.Get();
			if (!CA || !CB || CA == CB)
			{
				continue;
			}
			const FVector D = CA->GetActorLocation() - CB->GetActorLocation();
			if (D.Size2D() > 8000.f)
			{
				PairSide.Remove(A.Name + TEXT("|") + B.Name);
				continue;
			}
			const float Long = FVector::DotProduct(D, CB->GetActorForwardVector());
			const float Lat = FVector::DotProduct(D, CB->GetActorRightVector());
			const FString Key = A.Name + TEXT("|") + B.Name;
			const float Sign = Long >= 0.f ? 1.f : -1.f;
			if (const float* Prev = PairSide.Find(Key))
			{
				if (*Prev < 0.f && Sign > 0.f && FMath::Abs(Lat) > 150.f)
				{
					const bool bLeft = Lat < 0.f;
					(bLeft ? PassLeft : PassRight)++;
					PassLog += FString::Printf(TEXT("%s adelanta a %s por la %s en t=%.1f (%.0f / %.0f km/h); "), *A.Name, *B.Name,
						bLeft ? TEXT("IZQUIERDA") : TEXT("DERECHA"), Elapsed, CA->GetForwardSpeedKmh(), CB->GetForwardSpeedKmh());
				}
			}
			PairSide.Add(Key, Sign);
		}
	}
}

void ATrafficHighwayScenario::CameraTick()
{
	// Camara de persecucion (alta y algo a la izquierda) sobre el coche que se prueba.
	if (Cars.Num() == 0 || Cars.Num() > 8)
	{
		return;
	}
	const ATrafficCar* Subject = nullptr;
	for (const FCarInfo& I : Cars)
	{
		if (I.Role == TEXT("rapido") || I.Role == TEXT("solo"))
		{
			Subject = I.Car.Get();
		}
	}
	if (!Subject)
	{
		Subject = Cars[0].Car.Get();
	}
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (!Subject || !PC || !PC->GetPawn())
	{
		return;
	}
	const FVector Fwd = Subject->GetActorForwardVector();
	FVector Eye = Subject->GetActorLocation() - Fwd * 4000.f - Subject->GetActorRightVector() * 1200.f + FVector(0, 0, 2200.f);
	FVector Look = Subject->GetActorLocation() + Fwd * 2500.f;
	if (const UTrafficTrailerComponent* Trailer = Subject->FindComponentByClass<UTrafficTrailerComponent>())
	{
		// Camion: de costado y por detras, para ver el enganche y las ruedas del remolque.
		Eye = Subject->GetActorLocation() - Fwd * 2600.f - Subject->GetActorRightVector() * 1500.f + FVector(0, 0, 700.f);
		Look = Subject->GetActorLocation() - Fwd * 500.f + FVector(0, 0, 100.f);
		if (Elapsed - LastTrailerLogTime > 2.f)
		{
			LastTrailerLogTime = Elapsed;
			UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA camion %.0f s: %.1f km/h, articulacion %.1f grados, largo %.0f cm, sobresale %.0f cm, remolques %d"),
				Elapsed, Subject->GetForwardSpeedMs() * 3.6f, Trailer->GetArticulationDeg(), Subject->VehicleLengthCm,
				Subject->TrailerRearExtraCm, UTrafficTrailerComponent::GetNumTrailers());
		}
	}
	const FRotator Rot = (Look - Eye).Rotation();
	PC->GetPawn()->SetActorLocationAndRotation(Eye, Rot, false, nullptr, ETeleportType::TeleportPhysics);
	PC->SetControlRotation(Rot);
}

void ATrafficHighwayScenario::TraceTick()
{
	for (const FCarInfo& I : Cars)
	{
		const ATrafficCar* C = I.Car.Get();
		if (!C || C->IsHidden() || !C->SplineActor || !C->SplineActor->Spline)
		{
			continue;
		}
		const FTrafficCarDiagnostics& D = C->GetDiagnostics();
		float LateralCm = 0.f;
		{
			const FVector P = C->GetActorLocation();
			const float Key = C->SplineActor->Spline->FindInputKeyClosestToWorldLocation(P);
			const FVector Q = C->SplineActor->Spline->GetLocationAtSplineInputKey(Key, ESplineCoordinateSpace::World);
			const FVector R = C->SplineActor->Spline->GetRightVectorAtSplineInputKey(Key, ESplineCoordinateSpace::World);
			LateralCm = FVector::DotProduct(P - Q, R);
		}
		UChaosVehicleMovementComponent* MC = Cast<UChaosVehicleMovementComponent>(C->GetVehicleMovementComponent());
		const UTrafficVehicleLightsComponent* Lights = C->FindComponentByClass<UTrafficVehicleLightsComponent>();
		// Termino que limita la velocidad.
		struct FT { const TCHAR* N; float K; };
		const FT Terms[] = { { TEXT("libre"), D.FreeKmh }, { TEXT("curva"), D.CurvatureKmh }, { TEXT("lider"), D.FollowKmh },
			{ TEXT("sensor"), D.SensorKmh }, { TEXT("obstaculo"), D.ObstacleKmh }, { TEXT("fincarril"), D.EndOfLaneKmh } };
		const TCHAR* Lim = TEXT("libre");
		float MinK = 1.0e9f;
		for (const FT& T : Terms)
		{
			if (T.K > 0.f && T.K < MinK)
			{
				MinK = T.K;
				Lim = T.N;
			}
		}
		TraceCsv += FString::Printf(TEXT("%.1f,%s,%s,%s,%.0f,%.0f,%.0f,%.1f,%.1f,%.2f,%.2f,%d,%s,%s,%.0f,%d,%s,%.2f,%d,%s,%.0f,%.3f,%.2f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.3f\n"),
			Elapsed, *I.Name, *I.Role, *LaneLabel(C->SplineActor), C->GetCachedDistanceAlongSpline(C->SplineActor->Spline),
			C->GetActorLocation().X, C->GetActorLocation().Y, C->GetForwardSpeedKmh(), D.TargetKmh,
			MC ? MC->GetThrottleInput() : 0.f, MC ? MC->GetBrakeInput() : 0.f, MC ? MC->GetCurrentGear() : 0, Lim,
			*GetNameSafe(C->VehicleLeader).Replace(TEXT("BP_TrafficCar_"), TEXT("")), D.bHasLeader ? D.LeaderGapCm : -1.f,
			(int32)C->LaneChangeState, *LaneLabel(C->PendingTargetLane), C->GetLaneChangeProgress(),
			Lights ? Lights->GetIndicatorState() : -9, *D.SensorBlocker.Replace(TEXT("BP_TrafficCar_"), TEXT("")),
			D.SensorGapCm < 1.0e6f ? D.SensorGapCm : -1.f, C->GetDriverSpeedVsLimit(), C->GetDriverDecisiveness(), FMath::Min(D.CurvatureKmh, 999.f), FMath::Min(D.FreeKmh, 999.f), FMath::Min(D.FollowKmh, 999.f), FMath::Min(D.SensorKmh, 999.f), FMath::Min(D.ObstacleKmh, 999.f), FMath::Min(D.EndOfLaneKmh, 999.f), FMath::Min(D.IntersectionKmh, 999.f), FMath::Min(C->LastPursuitTurnRadiusCm / 100.f, 99999.f), LateralCm, MC ? MC->GetSteeringInput() : 0.f);
	}
}

void ATrafficHighwayScenario::SetupTestTunnel()
{
	ASplineRoad* Ref = FindLane(TEXT("Autovia_Cen_Resto"));
	if (!Ref || !Ref->Spline)
	{
		UE_LOG(LogTrafficHighway, Error, TEXT("AUTOVIA tunel: no encuentro Autovia_Cen_Resto"));
		return;
	}
	USplineComponent* Sp = Ref->Spline;
	const float Len = Sp->GetSplineLength();
	// Recta mas larga: tramo con rumbo constante (+-1,5 grados).
	const float Step = 1000.f;
	const float CosTol = FMath::Cos(FMath::DegreesToRadians(1.5f));
	float BestS0 = 0.f, BestLen = 0.f, RunS0 = 0.f;
	FVector RunDir = Sp->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
	for (float s = Step; s <= Len; s += Step)
	{
		const FVector D = Sp->GetDirectionAtDistanceAlongSpline(s, ESplineCoordinateSpace::World);
		if (FVector::DotProduct(D, RunDir) < CosTol)
		{
			if (s - Step - RunS0 > BestLen)
			{
				BestLen = s - Step - RunS0;
				BestS0 = RunS0;
			}
			RunS0 = s;
			RunDir = D;
		}
	}
	if (Len - RunS0 > BestLen)
	{
		BestLen = Len - RunS0;
		BestS0 = RunS0;
	}
	float TunnelLenCm = 40000.f;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficTunnelLength="), TunnelLenCm);
	TunnelLenCm = FMath::Min(TunnelLenCm, BestLen * 0.6f);
	const float Mid = BestS0 + BestLen * 0.5f;
	TunnelCenter = Sp->GetLocationAtDistanceAlongSpline(Mid, ESplineCoordinateSpace::World);
	TunnelDir = Sp->GetDirectionAtDistanceAlongSpline(Mid, ESplineCoordinateSpace::World).GetSafeNormal2D();
	TunnelHalfLen = TunnelLenCm * 0.5f;
	const FRotator Rot = TunnelDir.Rotation();
	const FVector Right = FRotationMatrix(Rot).GetUnitAxis(EAxis::Y);
	const FVector Up = FVector::UpVector;
	const float HalfWidth = 900.f, Height = 650.f;

	// Zona (diferida: la caja tiene que tener su tamano antes del BeginPlay, que es cuando marca los carriles).
	ATrafficTunnelZone* Zone = GetWorld()->SpawnActorDeferred<ATrafficTunnelZone>(ATrafficTunnelZone::StaticClass(),
		FTransform(Rot, TunnelCenter + Up * 300.f));
	if (Zone)
	{
		Zone->Box->SetBoxExtent(FVector(TunnelHalfLen, HalfWidth, 600.f));
		Zone->FinishSpawning(FTransform(Rot, TunnelCenter + Up * 300.f));
		TestTunnel = Zone;
	}
	// Tubo visible: techo y dos hastiales con el cubo basico del motor.
	if (UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
	{
		struct FPiece { FVector Offset; FVector Scale; };
		const FPiece Pieces[] = {
			{ Up * (Height + 25.f), FVector(TunnelLenCm / 100.f, (2.f * HalfWidth + 100.f) / 100.f, 0.5f) },
			{ Right * (HalfWidth + 25.f) + Up * (Height * 0.5f - 50.f), FVector(TunnelLenCm / 100.f, 0.5f, (Height + 100.f) / 100.f) },
			{ -Right * (HalfWidth + 25.f) + Up * (Height * 0.5f - 50.f), FVector(TunnelLenCm / 100.f, 0.5f, (Height + 100.f) / 100.f) },
		};
		for (const FPiece& P : Pieces)
		{
			AStaticMeshActor* A = GetWorld()->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform(Rot, TunnelCenter + P.Offset));
			if (A)
			{
				A->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
				A->GetStaticMeshComponent()->SetStaticMesh(Cube);
				A->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
				A->SetActorScale3D(P.Scale);
			}
		}
	}
	FParse::Value(FCommandLine::Get(), TEXT("TrafficTunnelCam="), TunnelCam);
	UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA tunel: %.0f m en la recta de %.0f m (S %.0f-%.0f del carril central), centro (%.0f, %.0f, %.0f), rumbo %.1f, camara '%s'"),
		TunnelLenCm / 100.f, BestLen / 100.f, (Mid - TunnelHalfLen) / 100.f, (Mid + TunnelHalfLen) / 100.f,
		TunnelCenter.X, TunnelCenter.Y, TunnelCenter.Z, Rot.Yaw, *TunnelCam);
}

void ATrafficHighwayScenario::SetupRenderBench()
{
	FString ClassPathStr = ClassPath(TEXT("SeatLeon"));
	FParse::Value(FCommandLine::Get(), TEXT("TrafficRenderClass="), ClassPathStr);
	UClass* Cls = LoadClass<ATrafficCar>(nullptr, *ClassPathStr);
	ASplineRoad* Ref = FindLane(TEXT("Autovia_Cen_Resto"));
	if (!Cls || !Ref || !Ref->Spline)
	{
		UE_LOG(LogTrafficHighway, Error, TEXT("AUTOVIA render: falta la clase %s o el carril central"), *ClassPathStr);
		DurationSec = 1.f;
		return;
	}
	RenderClassName = Cls->GetName();
	int32 N = 150;
	FParse::Value(FCommandLine::Get(), TEXT("TrafficCars="), N);
	USplineComponent* Sp = Ref->Spline;
	const float Len = Sp->GetSplineLength();
	// Rejilla junto a la recta mas larga (busqueda como la del tunel, simplificada: mitad del carril).
	const float Mid = Len * 0.5f;
	RenderDir = Sp->GetDirectionAtDistanceAlongSpline(Mid, ESplineCoordinateSpace::World).GetSafeNormal2D();
	const FVector Right = FRotationMatrix(RenderDir.Rotation()).GetUnitAxis(EAxis::Y);
	const FVector RoadP = Sp->GetLocationAtDistanceAlongSpline(Mid, ESplineCoordinateSpace::World);
	const int32 Cols = 10;
	const int32 Rows = FMath::DivideAndRoundUp(N, Cols);
	const float RowStep = 650.f, ColStep = 320.f;
	RenderCenter = RoadP + Right * 2500.f;
	const FRotator Rot = RenderDir.Rotation();
	int64 TrisLod0 = 0;
	int32 NumNanite = 0, NumPrims = 0;
	for (int32 i = 0; i < N; ++i)
	{
		const int32 R = i / Cols, C = i % Cols;
		const FVector P = RenderCenter + RenderDir * ((R - (Rows - 1) * 0.5f) * RowStep) + Right * ((C - (Cols - 1) * 0.5f) * ColStep) + FVector(0, 0, 5.f);
		ATrafficCar* Car = GetWorld()->SpawnActor<ATrafficCar>(Cls, FTransform(Rot, P));
		if (!Car)
		{
			continue;
		}
		// Inerte: sin IA ni fisica (solo se mide el render); las luces siguen (diurna). Los coches del pool nacen
		// ocultos hasta que se activan en un carril: aqui se muestran a mano.
		Car->SetActorTickEnabled(false);
		Car->SetActorHiddenInGame(false);
		TArray<UActorComponent*> Comps;
		Car->GetComponents(Comps);
		for (UActorComponent* AC : Comps)
		{
			if (AC && !AC->IsA<UTrafficVehicleLightsComponent>())
			{
				AC->SetComponentTickEnabled(false);
			}
			if (UPrimitiveComponent* Prim = Cast<UPrimitiveComponent>(AC))
			{
				Prim->SetSimulatePhysics(false);
				if (i == 0 && Prim->IsVisible())
				{
					++NumPrims;
					if (const UStaticMeshComponent* SMC = Cast<UStaticMeshComponent>(Prim))
					{
						if (SMC->GetStaticMesh())
						{
							TrisLod0 += SMC->GetStaticMesh()->GetNumTriangles(0);
							NumNanite += SMC->GetStaticMesh()->IsNaniteEnabled() ? 1 : 0;
						}
					}
					else if (const USkeletalMeshComponent* SK = Cast<USkeletalMeshComponent>(Prim))
					{
						const USkeletalMesh* SM = SK->GetSkeletalMeshAsset();
						const FSkeletalMeshRenderData* RD = SM ? SM->GetResourceForRendering() : nullptr;
						if (RD && RD->LODRenderData.Num() > 0)
						{
							TrisLod0 += RD->LODRenderData[0].GetTotalFaces();
						}
					}
				}
			}
		}
		Car->SetActorLocationAndRotation(P, Rot, false, nullptr, ETeleportType::ResetPhysics);
		RenderCars.Add(Car);
		RenderBase.Add(P);
	}
	const float GridLen = Rows * RowStep;
	RenderEye = RenderCenter - RenderDir * (GridLen * 0.5f + 2500.f) - Right * 1500.f + FVector(0, 0, 1400.f);
	RenderPhase = 0;
	RenderPhaseT = 0.f;
	if (GEngine)
	{
		GEngine->Exec(GetWorld(), TEXT("r.GPUStatsEnabled 1"));
		GEngine->Exec(GetWorld(), TEXT("r.GPUCsvStatsEnabled 1"));
	}
	UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA render: %d coches %s en rejilla %dx%d | por coche: %d mallas visibles, %lld triangulos LOD0, %d con Nanite"),
		RenderCars.Num(), *RenderClassName, Rows, Cols, NumPrims, TrisLod0, NumNanite);
}

void ATrafficHighwayScenario::RenderBenchTick(float DeltaTime)
{
	if (RenderPhase < 0)
	{
		return;
	}
	// Camara fija mirando la rejilla.
	if (APlayerController* PC = GetWorld()->GetFirstPlayerController())
	{
		if (PC->GetPawn())
		{
			const FRotator R = (RenderCenter - RenderEye).Rotation();
			PC->GetPawn()->SetActorLocationAndRotation(RenderEye, R, false, nullptr, ETeleportType::TeleportPhysics);
			PC->SetControlRotation(R);
		}
	}
	RenderPhaseT += DeltaTime;
	// Fase 2 (moviendose): todos los coches oscilan +-4 m a lo largo de la rejilla (invalida las sombras virtuales
	// cacheadas, como el trafico real).
	if (RenderPhase == 2 || RenderPhase == 3)
	{
		const float Off = 400.f * FMath::Sin(RenderPhaseT * 1.2f);
		for (int32 i = 0; i < RenderCars.Num(); ++i)
		{
			if (ATrafficCar* C = RenderCars[i].Get())
			{
				C->SetActorLocation(RenderBase[i] + RenderDir * Off, false, nullptr, ETeleportType::TeleportPhysics);
			}
		}
	}
	auto Mem = []()
	{
		const FPlatformMemoryStats St = FPlatformMemory::GetStats();
		return FString::Printf(TEXT("memoria proceso %.2f GB fisica, %.2f GB virtual"), St.UsedPhysical / 1073741824.0, St.UsedVirtual / 1073741824.0);
	};
	// 0: calentamiento (8 s) -> 1: medida parados (10 s) -> 2: arranque del movimiento (3 s) -> 3: medida moviendose (10 s)
	const float PhaseLen[] = { 8.f, 10.f, 3.f, 10.f };
	if (RenderPhaseT < PhaseLen[RenderPhase])
	{
		return;
	}
	RenderPhaseT = 0.f;
	if (RenderPhase == 0 || RenderPhase == 2)
	{
		GEngine->Exec(GetWorld(), TEXT("CsvProfile Start"));
		if (RenderPhase == 0)
		{
			GEngine->Exec(GetWorld(), TEXT("HighResShot 1600x900")); // comprobacion visual de la rejilla
		}
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA render %s: empieza medida %s"), *RenderClassName, RenderPhase == 0 ? TEXT("parados") : TEXT("moviendose"));
	}
	else
	{
		GEngine->Exec(GetWorld(), TEXT("CsvProfile Stop"));
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA render %s: fin medida %s | %s"), *RenderClassName, RenderPhase == 1 ? TEXT("parados") : TEXT("moviendose"), *Mem());
	}
	++RenderPhase;
	if (RenderPhase >= 4)
	{
		RenderPhase = -1;
		DurationSec = Elapsed + 3.f; // deja escribir el CSV y termina
	}
}

void ATrafficHighwayScenario::TunnelTick()
{
	if (!TestTunnel.IsValid())
	{
		return;
	}
	// Camara fija para capturas y audio: "boca" (fuera, mirando la entrada), "dentro" (a media galeria) o
	// "fuera" (misma posicion lateral que "dentro" pero en la recta antes del tunel).
	APlayerController* PC = GetWorld()->GetFirstPlayerController();
	if (PC && PC->GetPawn() && !TunnelCam.IsEmpty())
	{
		const FVector Right = FRotationMatrix(TunnelDir.Rotation()).GetUnitAxis(EAxis::Y);
		const FVector Entrance = TunnelCenter - TunnelDir * TunnelHalfLen;
		FVector Eye, Look;
		if (TunnelCam == TEXT("dentro"))
		{
			Eye = TunnelCenter - TunnelDir * 1000.f + Right * 700.f + FVector(0, 0, 450.f);
			Look = Eye + TunnelDir * 3000.f - Right * 700.f - FVector(0, 0, 300.f);
		}
		else if (TunnelCam == TEXT("fuera"))
		{
			Eye = Entrance - TunnelDir * 15000.f + Right * 700.f + FVector(0, 0, 450.f);
			Look = Eye + TunnelDir * 3000.f - Right * 700.f - FVector(0, 0, 300.f);
		}
		else
		{
			Eye = Entrance - TunnelDir * 5000.f + Right * 1600.f + FVector(0, 0, 900.f);
			Look = Entrance + TunnelDir * 1500.f;
		}
		const FRotator R = (Look - Eye).Rotation();
		PC->GetPawn()->SetActorLocationAndRotation(Eye, R, false, nullptr, ETeleportType::TeleportPhysics);
		PC->SetControlRotation(R);
	}
	TunnelTimer -= GetWorld()->GetDeltaSeconds();
	if (TunnelTimer > 0.f)
	{
		return;
	}
	TunnelTimer = 1.f;
	const ATrafficTunnelZone* Zone = TestTunnel.Get();
	int32 In = 0, InOn = 0, Before = 0, BeforeOn = 0, Out = 0, OutOn = 0;
	for (const FCarInfo& I : Cars)
	{
		const ATrafficCar* C = I.Car.Get();
		if (!C || C->IsHidden())
		{
			continue;
		}
		const UTrafficVehicleLightsComponent* L = C->FindComponentByClass<UTrafficVehicleLightsComponent>();
		const bool bOn = L && L->AreHeadlightsOn();
		const FVector P = C->GetActorLocation();
		// Posicion longitudinal respecto a la entrada, en el eje del tunel (solo para la recta del tunel).
		const float Along = FVector::DotProduct(P - TunnelCenter, TunnelDir) + TunnelHalfLen;
		const float Lateral = FMath::Abs(FVector::DotProduct(P - TunnelCenter, FRotationMatrix(TunnelDir.Rotation()).GetUnitAxis(EAxis::Y)));
		if (Zone->ContainsPoint(P + FVector(0, 0, 100.f)))
		{
			++In; InOn += bOn ? 1 : 0;
		}
		else if (Lateral < 1500.f && Along > -3000.f && Along < 0.f)
		{
			++Before; BeforeOn += bOn ? 1 : 0;   // a menos de 30 m de la boca: deben llevarlos ya
		}
		else if (Lateral > 1500.f || Along < -12000.f || Along > 2.f * TunnelHalfLen + 12000.f)
		{
			++Out; OutOn += bOn ? 1 : 0;          // lejos del tunel: deben ir con luz diurna
		}
	}
	TunInsideN += In; TunInsideOn += InOn; TunBeforeN += Before; TunBeforeOn += BeforeOn; TunOutsideN += Out; TunOutsideOn += OutOn;
	UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA tunel t=%.0f dentro %d/%d con faros | a <30 m de la boca %d/%d | lejos %d/%d"),
		Elapsed, InOn, In, BeforeOn, Before, OutOn, Out);
}

void ATrafficHighwayScenario::Finish()
{
	bFinished = true;
	if (TestTunnel.IsValid())
	{
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA TUNEL resumen: dentro %.1f%% con faros (%lld muestras) | a <30 m de la boca %.1f%% (%lld) | lejos %.1f%% (%lld)"),
			TunInsideN ? 100.0 * TunInsideOn / TunInsideN : 0.0, TunInsideN,
			TunBeforeN ? 100.0 * TunBeforeOn / TunBeforeN : 0.0, TunBeforeN,
			TunOutsideN ? 100.0 * TunOutsideOn / TunOutsideN : 0.0, TunOutsideN);
	}
	FFileHelper::SaveStringToFile(TraceCsv, *(OutBase + TEXT("_coches.csv")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	FFileHelper::SaveStringToFile(ChangesCsv, *(OutBase + TEXT("_carriles.csv")), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);

	// Resumen por coche (escenarios pequenos).
	if (Cars.Num() <= 8)
	{
		for (const FCarInfo& I : Cars)
		{
			const ATrafficCar* C = I.Car.Get();
			UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA %s %s: carril final %s, %d cambios de carril, %.0f km/h"), *ScenarioName, *I.Name,
				C ? *LaneLabel(C->SplineActor) : TEXT("-"), I.LaneChanges, C ? C->GetForwardSpeedKmh() : 0.f);
		}
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA %s adelantamientos: %d por la izquierda, %d por la derecha. %s"), *ScenarioName, PassLeft, PassRight, *PassLog);
	}
	// Detectores.
	const float Window = FMath::Max(1.f, Elapsed - DetectorStart);
	for (const FDetector& D : Detectors)
	{
		TArray<float> H = D.Headways;
		H.Sort();
		const float Med = H.Num() ? H[H.Num() / 2] : 0.f;
		const float P10 = H.Num() ? H[H.Num() / 10] : 0.f;
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA %s detector %s: %.0f veh/h, %.0f km/h, intervalo mediana %.1f s p10 %.1f s (%d pasos)"),
			*ScenarioName, *LaneLabel(D.Lane), D.Count * 3600.f / Window, D.Count ? D.SumKmh / D.Count : 0.0, Med, P10, D.Count);
	}
	if (Merges > 0 || ScenarioName == TEXT("avincorpora"))
	{
		auto Mean = [](const TArray<float>& A) { float S = 0.f; for (float V : A) S += V; return A.Num() ? S / A.Num() : 0.f; };
		// Coches que se quedaron parados al final del carril de aceleracion.
		int32 Stuck = 0;
		for (const FCarInfo& I : Cars)
		{
			const ATrafficCar* C = I.Car.Get();
			if (C && !C->IsHidden() && LaneLabel(C->SplineActor) == TEXT("Entrada_Aceleracion") && C->GetForwardSpeedKmh() < 5.f)
			{
				++Stuck;
			}
		}
		UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA %s incorporaciones: %d, a %.0f m del inicio del carril de aceleracion de media, a %.0f km/h; parados al final: %d"),
			*ScenarioName, Merges, Mean(MergeDistM), Mean(MergeKmh), Stuck);
	}
	UE_LOG(LogTrafficHighway, Display, TEXT("AUTOVIA_FIN %s -> %s_coches.csv"), *ScenarioName, *OutBase);
	if (FParse::Param(FCommandLine::Get(), TEXT("TrafficScenarioQuit")))
	{
		FPlatformMisc::RequestExit(false);
	}
}
