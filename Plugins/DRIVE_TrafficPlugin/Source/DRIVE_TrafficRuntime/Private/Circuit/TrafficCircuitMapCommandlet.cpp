// Nivel de pruebas con normativa espanola (circuito cerrado, glorieta y cruce en T con ceda el paso).
//
//   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficCircuitMap
//   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficCircuitMap -Autovia   (autovia de pruebas AutoviaES)
//
// Criterios (carretera convencional de calzada unica, arcen >= 1,5 m, VM 50 km/h):
//  - 3.1-IC Trazado: carril 3,50 m, arcen 1,50 m; curvas de R = 85 m (minimo para 50 km/h)
//    con clotoides de 42 m (A ~ 60 m). Sin peralte (el suelo es plano).
//  - Glorieta de un carril (Guia de nudos viarios): diametro exterior 44 m, anillo de 6 m,
//    isleta central de 16 m de radio, entradas y salidas tangentes con isleta separadora.
//    Circulacion en sentido antihorario; entradas con ceda el paso.
//  - Cruce en T: via con prioridad (la exterior) y via secundaria con ceda el paso (R-1),
//    bordillos de las esquinas de R = 10 m.
//  - 8.2-IC Marcas viales (VM <= 60): lineas de 0,10 m; separacion de sentidos discontinua
//    M-1.3 (2 m / 5,5 m) y continua M-2.2 antes de los nudos; borde continuo M-2.6;
//    linea de ceda el paso M-4.2 (0,40 m, trazos de 0,80 m y vanos de 0,40 m) y
//    triangulo de ceda el paso M-6.5.
//  - 8.1-IC Senalizacion vertical (convencional con arcen >= 1,5 m): triangulo de 1350 mm,
//    circulo de 900 mm, borde inferior a 1,8 m, 2,5 m desde el borde de la calzada, girada
//    3 grados hacia fuera, poste de 80 x 40. Advertencias a 150 m del nudo.
//
// Geometria en metros en un plano "mapa" (x = este, y = norte); en UE: X = x, Y = -y (cm).

#include "Circuit/TrafficCircuitMapCommandlet.h"

#include "Circuit/TrafficCircuitPopulator.h"
#include "Circuit/TrafficFleet.h"
#include "Circuit/TrafficRoadSurfaceActor.h"
#include "Circuit/TrafficSignActor.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/TrafficIntersectionController.h"
#include "Components/TrafficRoundaboutController.h"
#include "Dom/JsonObject.h"
#include "Engine/DirectionalLight.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "GameFramework/GameModeBase.h"
#include "GameFramework/PlayerStart.h"
#include "GameFramework/WorldSettings.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Materials/MaterialInterface.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "Objects/SplineRoad.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficCircuit, Log, All);

UTrafficCircuitMapCommandlet::UTrafficCircuitMapCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

#if WITH_EDITOR
namespace CircuitES
{
	using FV2 = FVector2D;

	// ---------------- Parametros de diseno (m) ----------------
	constexpr double HalfLane = 1.75;      // carril 3,50 m
	constexpr double CalzadaHalf = 3.5;    // dos carriles
	constexpr double PlatHalf = 5.0;       // + arcen 1,50 m
	constexpr double CornerR = 85.0;       // 3.1-IC: R min para VP 50 km/h
	constexpr double ClothL = 42.0;        // clotoide (A = sqrt(R L) ~ 60 m)
	constexpr double StraightH = 380.0;
	constexpr double StraightV = 130.0;

	constexpr double RRing = 19.0;         // eje del carril del anillo
	constexpr double ROut = 22.0;          // borde exterior de la calzada anular (D = 44 m)
	constexpr double RIn = 16.0;           // isleta central
	constexpr double LegR = 45.0;          // donde empiezan los ramales rectos
	constexpr double EntryDeg = 25.0;      // posicion angular de entradas/salidas respecto al eje del ramal
	constexpr double YieldR = 22.5;        // linea de ceda el paso de la glorieta

	constexpr double TBox = 10.0;          // semiancho del cruce en T en la via principal
	constexpr double MinorApproachEnd = 6.5;  // fin del acceso secundario (bajo el eje de la principal)
	constexpr double MinorExitStart = 10.0;   // inicio de la salida hacia la secundaria
	constexpr double CurbR = 10.0;         // bordillo de las esquinas del cruce

	constexpr double ApproachLen = 140.0;  // tramo de acceso (cubre el hueco critico a 50 km/h)
	constexpr double ExitStubLen = 30.0;

	constexpr double LineW = 0.10;         // 8.2-IC, VM <= 60
	constexpr float ZAsphalt = 1.0f;       // cm
	constexpr float ZMark = 1.6f;
	constexpr float ZIsland = 15.0f;

	enum EMat : int32 { MatAsphalt = 0, MatMark = 1, MatCurb = 2, MatGrass = 3 };

	FVector U(const FV2& m, float Zcm = 0.f) { return FVector(m.X * 100.0, -m.Y * 100.0, Zcm); }
	FV2 RightOf(const FV2& d) { return FV2(d.Y, -d.X); }
	FV2 Polar(double R, double Deg) { const double A = FMath::DegreesToRadians(Deg); return FV2(R * FMath::Cos(A), R * FMath::Sin(A)); }
	FV2 TangentCCW(double Deg) { const double A = FMath::DegreesToRadians(Deg); return FV2(-FMath::Sin(A), FMath::Cos(A)); }

	// ---------------- Polilinea con abscisa ----------------
	struct FPath
	{
		TArray<FV2> P;
		TArray<double> S;

		void Finalize()
		{
			// quitar puntos repetidos
			TArray<FV2> Q;
			for (const FV2& p : P)
			{
				if (Q.Num() == 0 || FV2::Distance(Q.Last(), p) > 1e-4)
				{
					Q.Add(p);
				}
			}
			P = MoveTemp(Q);
			S.SetNum(P.Num());
			if (P.Num() == 0)
			{
				return;
			}
			S[0] = 0.0;
			for (int32 i = 1; i < P.Num(); ++i)
			{
				S[i] = S[i - 1] + FV2::Distance(P[i - 1], P[i]);
			}
		}

		double Len() const { return S.Num() ? S.Last() : 0.0; }

		int32 Seg(double s) const
		{
			if (P.Num() < 2)
			{
				return 0;
			}
			int32 lo = 0, hi = P.Num() - 1;
			while (hi - lo > 1)
			{
				const int32 mid = (lo + hi) / 2;
				(S[mid] <= s ? lo : hi) = mid;
			}
			return lo;
		}

		FV2 At(double s) const
		{
			if (P.Num() == 1) return P[0];
			s = FMath::Clamp(s, 0.0, Len());
			const int32 i = Seg(s);
			const double L = FMath::Max(1e-9, S[i + 1] - S[i]);
			return FMath::Lerp(P[i], P[i + 1], (s - S[i]) / L);
		}

		FV2 Dir(double s) const
		{
			s = FMath::Clamp(s, 0.0, Len());
			const int32 i = Seg(s);
			return (P[i + 1] - P[i]).GetSafeNormal();
		}

		FPath Sub(double a, double b, double Step = 1.0) const
		{
			FPath R;
			a = FMath::Clamp(a, 0.0, Len());
			b = FMath::Clamp(b, 0.0, Len());
			if (b <= a)
			{
				return R;
			}
			const int32 N = FMath::Max(1, FMath::CeilToInt((b - a) / Step));
			for (int32 k = 0; k <= N; ++k)
			{
				R.P.Add(At(a + (b - a) * k / N));
			}
			R.Finalize();
			return R;
		}

		FPath Offset(double d) const
		{
			FPath R;
			const int32 N = P.Num();
			for (int32 i = 0; i < N; ++i)
			{
				FV2 t;
				if (i == 0) t = P[1] - P[0];
				else if (i == N - 1) t = P[N - 1] - P[N - 2];
				else t = (P[i + 1] - P[i]).GetSafeNormal() + (P[i] - P[i - 1]).GetSafeNormal();
				R.P.Add(P[i] + RightOf(t.GetSafeNormal()) * d);
			}
			R.Finalize();
			return R;
		}

		FPath Reversed() const
		{
			FPath R;
			for (int32 i = P.Num() - 1; i >= 0; --i)
			{
				R.P.Add(P[i]);
			}
			R.Finalize();
			return R;
		}

		static FPath Concat(const FPath& A, const FPath& B)
		{
			FPath R;
			R.P = A.P;
			R.P.Append(B.P);
			R.Finalize();
			return R;
		}

		/** Primera abscisa donde la distancia a C cruza el radio R (o -1). */
		double SAtRadius(const FV2& C, double R) const
		{
			for (int32 i = 0; i + 1 < P.Num(); ++i)
			{
				const double r0 = FV2::Distance(P[i], C), r1 = FV2::Distance(P[i + 1], C);
				if ((r0 - R) * (r1 - R) <= 0.0 && r0 != r1)
				{
					return S[i] + (S[i + 1] - S[i]) * (R - r0) / (r1 - r0);
				}
			}
			return -1.0;
		}
	};

	FPath Line(const FV2& A, const FV2& B, double Step = 1.0)
	{
		FPath R;
		const int32 N = FMath::Max(1, FMath::CeilToInt(FV2::Distance(A, B) / Step));
		for (int32 k = 0; k <= N; ++k)
		{
			R.P.Add(FMath::Lerp(A, B, double(k) / N));
		}
		R.Finalize();
		return R;
	}

	FPath Cubic(const FV2& P0, const FV2& D0, const FV2& P3, const FV2& D3, double H0, double H3, int32 N = 40)
	{
		const FV2 P1 = P0 + D0 * H0, P2 = P3 - D3 * H3;
		FPath R;
		for (int32 k = 0; k <= N; ++k)
		{
			const double t = double(k) / N, u = 1.0 - t;
			R.P.Add(P0 * (u * u * u) + P1 * (3 * u * u * t) + P2 * (3 * u * t * t) + P3 * (t * t * t));
		}
		R.Finalize();
		return R;
	}

	FPath Arc(const FV2& C, double R, double Deg0, double Deg1, double StepM = 1.0)
	{
		FPath Out;
		const double L = FMath::Abs(FMath::DegreesToRadians(Deg1 - Deg0)) * R;
		const int32 N = FMath::Max(2, FMath::CeilToInt(L / StepM));
		for (int32 k = 0; k <= N; ++k)
		{
			Out.P.Add(C + Polar(R, FMath::Lerp(Deg0, Deg1, double(k) / N)));
		}
		Out.Finalize();
		return Out;
	}

	/** Eje del circuito: rectangulo con curvas de clotoide + circulo + clotoide, empezando en el
	 *  centro del lado inferior rumbo este y girando a la izquierda (cerrado por simetria). */
	FPath BuildLoop()
	{
		struct FPiece { double Len; double K0; double K1; };
		TArray<FPiece> Pieces;
		const double ArcLen = CornerR * UE_HALF_PI - ClothL;
		auto Corner = [&]()
		{
			Pieces.Add({ ClothL, 0.0, 1.0 / CornerR });
			Pieces.Add({ ArcLen, 1.0 / CornerR, 1.0 / CornerR });
			Pieces.Add({ ClothL, 1.0 / CornerR, 0.0 });
		};
		Pieces.Add({ StraightH * 0.5, 0, 0 }); Corner();
		Pieces.Add({ StraightV, 0, 0 }); Corner();
		Pieces.Add({ StraightH, 0, 0 }); Corner();
		Pieces.Add({ StraightV, 0, 0 }); Corner();
		Pieces.Add({ StraightH * 0.5, 0, 0 });

		FPath R;
		FV2 Pos(0, 0);
		double Th = 0.0;
		const double Ds = 0.5;
		R.P.Add(Pos);
		for (const FPiece& Pc : Pieces)
		{
			const int32 N = FMath::Max(1, FMath::RoundToInt(Pc.Len / Ds));
			const double d = Pc.Len / N;
			for (int32 k = 0; k < N; ++k)
			{
				const double t = (k + 0.5) / N;
				const double K = FMath::Lerp(Pc.K0, Pc.K1, t);
				const double ThMid = Th + K * d * 0.5;
				Pos += FV2(FMath::Cos(ThMid), FMath::Sin(ThMid)) * d;
				Th += K * d;
				R.P.Add(Pos);
			}
		}
		R.P.Last() = R.P[0]; // cierre exacto
		// Centrar: el lado inferior queda en y = -Ly.
		double MinY = 1e9, MaxY = -1e9;
		for (const FV2& p : R.P) { MinY = FMath::Min(MinY, p.Y); MaxY = FMath::Max(MaxY, p.Y); }
		const double Cy = 0.5 * (MinY + MaxY);
		for (FV2& p : R.P) { p.Y -= Cy; }
		R.Finalize();
		return R;
	}

	// ---------------- Construccion del nivel ----------------
	struct FBuilder
	{
		UWorld* W = nullptr;
		ATrafficRoadSurfaceActor* Surface = nullptr;
		TArray<ASplineRoad*> AllRoads;
		TSharedPtr<FJsonObject> SignMeta;
		TMap<FString, UMaterialInterface*> SignMaterials;
		UMaterialInterface* Galv = nullptr;
		int32 SignCount = 0;

		// ---- superficie ----
		void Strip(const FPath& Path, double A, double B, int32 Mat, float Z)
		{
			if (Path.P.Num() < 2) return;
			const FPath L = Path.Offset(A), R = Path.Offset(B);
			FTrafficRoadStrip S;
			for (int32 i = 0; i < L.P.Num() && i < R.P.Num(); ++i)
			{
				S.Left.Add(U(L.P[i], Z));
				S.Right.Add(U(R.P[i], Z));
			}
			S.Material = Mat;
			Surface->Strips.Add(MoveTemp(S));
		}

		void Wall(const FPath& Ring, float Z0, float Z1, int32 Mat)
		{
			FTrafficRoadStrip S;
			for (const FV2& p : Ring.P)
			{
				S.Left.Add(U(p, Z0));
				S.Right.Add(U(p, Z1));
			}
			S.Material = Mat;
			Surface->Strips.Add(MoveTemp(S));
		}

		void Fan(const FV2& C, const FPath& Ring, bool bClosed, int32 Mat, float Z)
		{
			FTrafficRoadFan F;
			F.Center = U(C, Z);
			for (const FV2& p : Ring.P) F.Ring.Add(U(p, Z));
			F.bClosed = bClosed;
			F.Material = Mat;
			Surface->Fans.Add(MoveTemp(F));
		}

		/** Linea longitudinal centrada en Offset; Dash/Gap = 0 -> continua. */
		void LineMark(const FPath& Path, double S0, double S1, double Offset, double Width, double Dash = 0.0, double Gap = 0.0)
		{
			S0 = FMath::Max(0.0, S0);
			S1 = FMath::Min(Path.Len(), S1);
			if (S1 - S0 < 0.05) return;
			if (Dash <= 0.0)
			{
				Strip(Path.Sub(S0, S1, 1.0), Offset - Width * 0.5, Offset + Width * 0.5, MatMark, ZMark);
				return;
			}
			for (double s = S0; s < S1; s += Dash + Gap)
			{
				const double e = FMath::Min(S1, s + Dash);
				if (e - s > 0.1)
				{
					Strip(Path.Sub(s, e, 0.5), Offset - Width * 0.5, Offset + Width * 0.5, MatMark, ZMark);
				}
			}
		}

		/** Linea transversal de ceda el paso M-4.2 sobre un tramo recto (de A a B). */
		void YieldLine(const FV2& A, const FV2& B)
		{
			LineMark(Line(A, B, 0.2), 0.0, FV2::Distance(A, B), 0.0, 0.40, 0.80, 0.40);
		}

		/** Triangulo de ceda el paso M-6.5: base en BaseCenter, vertice hacia el que llega (-Dir). */
		void YieldTriangle(const FV2& BaseCenter, const FV2& Dir)
		{
			const double Len = 3.6, Base = 1.2, Stroke = 0.20; // VM <= 60
			const FV2 n = RightOf(Dir);
			const FV2 B0 = BaseCenter + n * (Base * 0.5), B1 = BaseCenter - n * (Base * 0.5);
			const FV2 Apex = BaseCenter - Dir * Len;
			for (const TPair<FV2, FV2>& E : { TPair<FV2, FV2>(B1, B0), TPair<FV2, FV2>(B0, Apex), TPair<FV2, FV2>(Apex, B1) })
			{
				Strip(Line(E.Key, E.Value, 0.5), -Stroke * 0.5, Stroke * 0.5, MatMark, ZMark);
			}
		}

		// ---- carriles ----
		ASplineRoad* Lane(const FPath& Path, const FString& Label, float SpeedKmh = 50.f, bool bClosed = false)
		{
			if (Path.P.Num() < 2) return nullptr;
			const FTransform T(FRotator::ZeroRotator, U(Path.P[0]));
			ASplineRoad* Road = W->SpawnActorDeferred<ASplineRoad>(ASplineRoad::StaticClass(), T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
			if (!Road) return nullptr;
			Road->SetActorLabel(Label);
			Road->LaneSide = ETrafficLaneSide::RightMost;
			Road->LaneSpeedLimitKmh = SpeedKmh;
			Road->bOverrideSpeedLimit = true;

			USplineComponent* S = Road->Spline;
			S->ClearSplinePoints(false);
			const double Step = Path.Len() < 60.0 ? 2.0 : 4.0;
			const FPath R = Path.Sub(0.0, Path.Len(), Step);
			const int32 Count = bClosed ? R.P.Num() - 1 : R.P.Num();
			for (int32 i = 0; i < Count; ++i)
			{
				S->AddSplinePoint(U(R.P[i]), ESplineCoordinateSpace::World, false);
			}
			S->SetClosedLoop(bClosed, false);
			S->UpdateSpline();
			AllRoads.Add(Road);
			return Road;
		}

		/** Parte un carril completo en salida (opcional), tramo central y acceso (opcional). */
		void Chain(const FPath& Full, const FString& Name, double ExitLen, double ApproachLength,
			ASplineRoad*& OutExit, ASplineRoad*& OutMid, ASplineRoad*& OutApproach)
		{
			const double L = Full.Len();
			const double A = ExitLen, B = ApproachLength > 0.0 ? L - ApproachLength : L;
			OutExit = ExitLen > 0.0 ? Lane(Full.Sub(0.0, A), Name + TEXT("_Salida")) : nullptr;
			OutMid = Lane(Full.Sub(ExitLen > 0.0 ? A : 0.0, B), Name + TEXT("_Tramo"));
			OutApproach = ApproachLength > 0.0 ? Lane(Full.Sub(B, L), Name + TEXT("_Acceso")) : nullptr;
			if (OutExit) OutExit->NextRoads = { OutMid };
			if (OutMid && OutApproach) OutMid->NextRoads = { OutApproach };
		}

		// ---- senales ----
		void Sign(const FV2& Pos, const FV2& TrafficDir, const TArray<FString>& Keys, bool bRightSide = true)
		{
			// Mira hacia el que llega, girada 3 grados hacia fuera de la calzada (8.1-IC 3.4.4).
			const FV2 Out = bRightSide ? RightOf(TrafficDir) : -RightOf(TrafficDir);
			const double G = FMath::DegreesToRadians(3.0);
			const FV2 Face = (-TrafficDir * FMath::Cos(G) + Out * FMath::Sin(G)).GetSafeNormal();
			const FVector FaceU(Face.X, -Face.Y, 0.0);
			const FRotator Rot(0.f, FMath::RadiansToDegrees(FMath::Atan2(FaceU.Y, FaceU.X)), 0.f);

			FActorSpawnParameters P;
			P.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			ATrafficSignActor* A = W->SpawnActor<ATrafficSignActor>(U(Pos), Rot, P);
			if (!A) return;
			FString Label = TEXT("Senal");
			for (const FString& K : Keys)
			{
				const TSharedPtr<FJsonObject>* M = nullptr;
				if (!SignMeta.IsValid() || !SignMeta->TryGetObjectField(K, M) || !M)
				{
					UE_LOG(LogTrafficCircuit, Warning, TEXT("Senal sin datos: %s"), *K);
					continue;
				}
				FTrafficSignPlate Plate;
				Plate.Code = (*M)->GetStringField(TEXT("codigo"));
				Plate.LaminaMm = FVector2D((*M)->GetNumberField(TEXT("lamina_w_mm")), (*M)->GetNumberField(TEXT("lamina_h_mm")));
				// Convencional con arcen >= 1,5 m: triangulo 1350, circulo 900 = tamano dibujado.
				const double Dibujo = (*M)->GetNumberField(TEXT("dibujo_mm"));
				const double Objetivo = (*M)->GetBoolField(TEXT("triangular")) ? 1350.0 : 900.0;
				Plate.Scale = float(Objetivo / Dibujo);
				for (const TSharedPtr<FJsonValue>& V : (*M)->GetArrayField(TEXT("contorno_mm")))
				{
					const TArray<TSharedPtr<FJsonValue>>& XY = V->AsArray();
					Plate.OutlineMm.Add(FVector2D(XY[0]->AsNumber(), XY[1]->AsNumber()));
				}
				Plate.FaceMaterial = SignMaterials.FindRef(K);
				A->Plates.Add(MoveTemp(Plate));
				Label += TEXT("_") + K;
			}
			A->GalvanizedMaterial = Galv;
			A->BottomHeightCm = 180.f;
			A->SetActorLabel(FString::Printf(TEXT("%s_%02d"), *Label, ++SignCount));
			A->Rebuild();
		}

		/** Senal en el lado derecho de un carril, a 2,5 m del borde de la calzada (8.1-IC). */
		void SignAlong(const FPath& LanePath, double S, const TArray<FString>& Keys, double PlateHalfWidth)
		{
			S = FMath::Clamp(S, 0.0, LanePath.Len());
			const FV2 D = LanePath.Dir(S);
			const FV2 Pos = LanePath.At(S) + RightOf(D) * (HalfLane + 2.5 + PlateHalfWidth);
			Sign(Pos, D, Keys);
		}
	};

	// ---------------- Texturas y materiales de las senales ----------------
	bool SavePackageTo(UPackage* Pkg, UObject* Asset, const FString& LongName, const FString& Ext)
	{
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Pkg, Asset, *FPackageName::LongPackageNameToFilename(LongName, Ext), Args);
	}

	UTexture2D* ImportPng(const FString& File, const FString& AssetName)
	{
		TArray<uint8> Data;
		if (!FFileHelper::LoadFileToArray(Data, *File))
		{
			UE_LOG(LogTrafficCircuit, Error, TEXT("No se puede leer %s"), *File);
			return nullptr;
		}
		IImageWrapperModule& IWM = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
		TSharedPtr<IImageWrapper> IW = IWM.CreateImageWrapper(EImageFormat::PNG);
		TArray<uint8> Raw;
		if (!IW.IsValid() || !IW->SetCompressed(Data.GetData(), Data.Num()) || !IW->GetRaw(ERGBFormat::BGRA, 8, Raw))
		{
			UE_LOG(LogTrafficCircuit, Error, TEXT("PNG no valido: %s"), *File);
			return nullptr;
		}
		const FString LongName = TEXT("/Game/TrafficSystem/Circuito/Senales/") + AssetName;
		UPackage* Pkg = CreatePackage(*LongName);
		Pkg->FullyLoad();
		UTexture2D* T = NewObject<UTexture2D>(Pkg, *AssetName, RF_Public | RF_Standalone);
		T->Source.Init(IW->GetWidth(), IW->GetHeight(), 1, 1, TSF_BGRA8, Raw.GetData());
		T->SRGB = true;
		T->AddressX = TA_Clamp;
		T->AddressY = TA_Clamp;
		T->LODGroup = TEXTUREGROUP_World;
		T->PostEditChange();
		FAssetRegistryModule::AssetCreated(T);
		SavePackageTo(Pkg, T, LongName, FPackageName::GetAssetPackageExtension());
		return T;
	}

	UMaterialInterface* MakeSignMaterial(UMaterialInterface* Parent, UTexture2D* Tex, const FString& AssetName)
	{
		const FString LongName = TEXT("/Game/TrafficSystem/Circuito/Senales/") + AssetName;
		UPackage* Pkg = CreatePackage(*LongName);
		Pkg->FullyLoad();
		UMaterialInstanceConstant* MI = NewObject<UMaterialInstanceConstant>(Pkg, *AssetName, RF_Public | RF_Standalone);
		MI->SetParentEditorOnly(Parent);
		MI->SetTextureParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Cara")), Tex);
		MI->PostEditChange();
		FAssetRegistryModule::AssetCreated(MI);
		SavePackageTo(Pkg, MI, LongName, FPackageName::GetAssetPackageExtension());
		return MI;
	}

	// =====================================================================================================
	// Autovia de pruebas (-Autovia): ovalo de un solo sentido con 3 carriles (3,50 m) a 120 km/h, curvas de autovia
	// (R = 750 m con clotoides de 120 m, 3.1-IC), salida con carril de deceleracion, via de servicio y entrada con
	// carril de aceleracion en la recta inferior. Sentido antihorario: la derecha del conductor es el exterior.
	// =====================================================================================================
	namespace Autovia
	{
		constexpr double Ls = 1000.0;        // rectas
		constexpr double R = 750.0;          // curvas
		constexpr double ClothL = 120.0;
		constexpr double LaneW = 3.5;
		constexpr int32 NumLanes = 3;
		constexpr double ShoulderL = 1.0, ShoulderR = 2.5;
		// Abscisas en la recta inferior (s = 0 en su extremo oeste, rumbo este).
		constexpr double Dec0 = 100.0, Dec1 = 300.0;   // carril de deceleracion (paralelo, 200 m)
		constexpr double Acc0 = 700.0, Acc1 = 950.0;   // carril de aceleracion (paralelo, 250 m)
		constexpr double ServiceDrop = 55.0;           // la via de servicio va 55 m al sur del eje
		constexpr double LineLane = 0.15, LineEdge = 0.30;
		constexpr double M11Dash = 5.0, M11Gap = 12.0; // separacion de carriles, VM > 100
		constexpr double M17Dash = 1.0, M17Gap = 1.0;  // carriles de aceleracion y deceleracion

		/** Borde izquierdo (mediana) de la calzada: rectas y curvas con clotoide, cerrado. Empieza en el extremo oeste
		 *  de la recta inferior rumbo este. */
		FPath BuildAxis()
		{
			struct FPiece { double Len; double K0; double K1; };
			TArray<FPiece> Pieces;
			auto Corner = [&]()
			{
				Pieces.Add({ ClothL, 0.0, 1.0 / R });
				Pieces.Add({ R * UE_PI - ClothL, 1.0 / R, 1.0 / R });
				Pieces.Add({ ClothL, 1.0 / R, 0.0 });
			};
			Pieces.Add({ Ls, 0, 0 }); Corner();
			Pieces.Add({ Ls, 0, 0 }); Corner();
			FPath P;
			FV2 Pos(0, 0);
			double Th = 0.0;
			const double Ds = 1.0;
			P.P.Add(Pos);
			for (const FPiece& Pc : Pieces)
			{
				const int32 N = FMath::Max(1, FMath::RoundToInt(Pc.Len / Ds));
				const double d = Pc.Len / N;
				for (int32 k = 0; k < N; ++k)
				{
					const double t = (k + 0.5) / N;
					const double K = FMath::Lerp(Pc.K0, Pc.K1, t);
					const double ThMid = Th + K * d * 0.5;
					Pos += FV2(FMath::Cos(ThMid), FMath::Sin(ThMid)) * d;
					Th += K * d;
					P.P.Add(Pos);
				}
			}
			P.P.Last() = P.P[0];
			// Centrar en el origen.
			FV2 Mn(1e9, 1e9), Mx(-1e9, -1e9);
			for (const FV2& p : P.P) { Mn.X = FMath::Min(Mn.X, p.X); Mn.Y = FMath::Min(Mn.Y, p.Y); Mx.X = FMath::Max(Mx.X, p.X); Mx.Y = FMath::Max(Mx.Y, p.Y); }
			const FV2 C = (Mn + Mx) * 0.5;
			for (FV2& p : P.P) { p -= C; }
			P.Finalize();
			return P;
		}

		/** Tramo del eje entre dos abscisas, dando la vuelta por el cierre si B < A. */
		FPath Span(const FPath& Axis, double A, double B)
		{
			if (B > A) return Axis.Sub(A, B);
			return FPath::Concat(Axis.Sub(A, Axis.Len()), Axis.Sub(0.0, B));
		}
	}

	int32 BuildAutoviaLevel(FBuilder& B, UMaterialInterface* MAsfalto, UMaterialInterface* MMarca, UMaterialInterface* MBordillo, UMaterialInterface* MCesped)
	{
		using namespace Autovia;
		const FPath Axis = BuildAxis();
		const double Lap = Axis.Len();
		FV2 Mn(1e9, 1e9), Mx(-1e9, -1e9);
		for (const FV2& p : Axis.P) { Mn.X = FMath::Min(Mn.X, p.X); Mn.Y = FMath::Min(Mn.Y, p.Y); Mx.X = FMath::Max(Mx.X, p.X); Mx.Y = FMath::Max(Mx.Y, p.Y); }
		UE_LOG(LogTrafficCircuit, Display, TEXT("Autovia: %.0f x %.0f m, vuelta %.0f m"), Mx.X - Mn.X, Mx.Y - Mn.Y, Lap);

		// ---- Mundo ----
		const FString PackageName = TEXT("/Game/TrafficSystem/Circuito/AutoviaES");
		{
			const FString Existing = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
			if (IFileManager::Get().FileExists(*Existing))
			{
				IFileManager::Get().Delete(*Existing, false, true);
			}
		}
		UPackage* Package = CreatePackage(*PackageName);
		Package->FullyLoad();
		UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false, FName(TEXT("AutoviaES")), Package);
		if (!World)
		{
			return 1;
		}
		World->SetFlags(RF_Public | RF_Standalone);
		if (AWorldSettings* WS = World->GetWorldSettings())
		{
			WS->DefaultGameMode = AGameModeBase::StaticClass();
		}
		B.W = World;
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		if (UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
		{
			AStaticMeshActor* Ground = World->SpawnActor<AStaticMeshActor>(FVector(0.f, 0.f, -50.f), FRotator::ZeroRotator, SP);
			Ground->SetActorLabel(TEXT("Suelo"));
			UStaticMeshComponent* SMC = Ground->GetStaticMeshComponent();
			SMC->SetMobility(EComponentMobility::Movable);
			SMC->SetStaticMesh(Cube);
			SMC->SetWorldScale3D(FVector(float(Mx.X - Mn.X + 600.0), float(Mx.Y - Mn.Y + 600.0), 1.f));
			SMC->SetCollisionProfileName(TEXT("BlockAll"));
			if (MCesped) SMC->SetMaterial(0, MCesped);
		}
		if (ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-42.f, 35.f, 0.f), SP))
		{
			if (UDirectionalLightComponent* DLC = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
			{
				DLC->SetMobility(EComponentMobility::Movable);
				DLC->SetAtmosphereSunLight(true);
				DLC->SetIntensity(10.f);
			}
		}
		if (UClass* SkyAtmoClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.SkyAtmosphere")))
		{
			World->SpawnActor(SkyAtmoClass, &FTransform::Identity, SP);
		}
		if (ASkyLight* Sky = World->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, SP))
		{
			if (USkyLightComponent* SLC = Sky->GetLightComponent())
			{
				SLC->SetMobility(EComponentMobility::Movable);
				SLC->bRealTimeCapture = true;
			}
		}
		B.Surface = World->SpawnActor<ATrafficRoadSurfaceActor>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		B.Surface->SetActorLabel(TEXT("Calzada"));
		B.Surface->Materials = { MAsfalto, MMarca, MBordillo ? MBordillo : MAsfalto, MCesped ? MCesped : MAsfalto };

		// ---- Carriles de la autovia: 4 tramos por carril (deceleracion, centro, aceleracion, resto) ----
		const double Cuts[5] = { Dec0, Dec1, Acc0, Acc1, Lap + Dec0 };
		static const TCHAR* SegName[4] = { TEXT("Deceleracion"), TEXT("Centro"), TEXT("Aceleracion"), TEXT("Resto") };
		static const TCHAR* LaneName[NumLanes] = { TEXT("Izq"), TEXT("Cen"), TEXT("Der") };
		static const ETrafficLaneSide Sides[NumLanes] = { ETrafficLaneSide::LeftMost, ETrafficLaneSide::Middle, ETrafficLaneSide::RightMost };
		ASplineRoad* Main[NumLanes][4] = {};
		for (int32 L = 0; L < NumLanes; ++L)
		{
			const double Off = (L + 0.5) * LaneW;
			for (int32 Sg = 0; Sg < 4; ++Sg)
			{
				const double A = Cuts[Sg], Bc = Cuts[Sg + 1];
				const FPath P = (Bc <= Lap) ? Axis.Sub(A, Bc).Offset(Off) : Span(Axis, A, Bc - Lap).Offset(Off);
				ASplineRoad* Road = B.Lane(P, FString::Printf(TEXT("Autovia_%s_%s"), LaneName[L], SegName[Sg]), 120.f);
				Road->LaneSide = Sides[L];
				Main[L][Sg] = Road;
			}
		}
		for (int32 L = 0; L < NumLanes; ++L)
		{
			for (int32 Sg = 0; Sg < 4; ++Sg)
			{
				ASplineRoad* Road = Main[L][Sg];
				Road->NextRoads = { Main[L][(Sg + 1) % 4] };
				Road->LeftParallel = L > 0 ? Main[L - 1][Sg] : nullptr;
				Road->RightParallel = L + 1 < NumLanes ? Main[L + 1][Sg] : nullptr;
			}
		}

		// ---- Salida: carril de deceleracion, ramal, via de servicio, ramal de entrada y carril de aceleracion ----
		const double OffAux = (NumLanes + 0.5) * LaneW;               // eje de los carriles auxiliares
		const FPath DecPath = Axis.Sub(Dec0, Dec1).Offset(OffAux);
		const FPath AccPath = Axis.Sub(Acc0, Acc1).Offset(OffAux);
		const FV2 ExitP0 = DecPath.P.Last(), EntryP3 = AccPath.P[0];
		const double ServiceY = Axis.At(Dec0).Y - ServiceDrop;
		const double RampLen = 150.0;
		const FV2 SvcA(ExitP0.X + RampLen, ServiceY), SvcB(EntryP3.X - RampLen, ServiceY);
		const FPath ExitRamp = Cubic(ExitP0, FV2(1, 0), SvcA, FV2(1, 0), 60.0, 60.0, 60);
		const FPath Service = Line(SvcA, SvcB, 1.0);
		const FPath EntryRamp = Cubic(SvcB, FV2(1, 0), EntryP3, FV2(1, 0), 60.0, 60.0, 60);

		ASplineRoad* DecLane = B.Lane(DecPath, TEXT("Salida_Deceleracion"), 80.f);
		ASplineRoad* ExitLane = B.Lane(ExitRamp, TEXT("Salida_Ramal"), 60.f);
		ASplineRoad* SvcLane = B.Lane(Service, TEXT("Via_Servicio"), 60.f);
		ASplineRoad* EntryLane = B.Lane(EntryRamp, TEXT("Entrada_Ramal"), 60.f);
		ASplineRoad* AccLane = B.Lane(AccPath, TEXT("Entrada_Aceleracion"), 120.f);
		DecLane->NextRoads = { ExitLane };
		ExitLane->NextRoads = { SvcLane };
		SvcLane->NextRoads = { EntryLane };
		EntryLane->NextRoads = { AccLane };
		// Carril de aceleracion: incorporacion obligatoria al carril derecho en toda su longitud.
		AccLane->bIsForcedMergeLane = true;
		AccLane->MergeTargetLane = Main[NumLanes - 1][2];
		AccLane->MergeDecisionStartCm = float((Acc1 - Acc0) * 100.0);
		AccLane->LeftParallel = Main[NumLanes - 1][2];
		// Los carriles auxiliares no son candidatos para el trafico de paso (la logica de salida los usara a proposito).
		DecLane->LeftParallel = Main[NumLanes - 1][0];

		// ---- Superficie ----
		B.Strip(Axis, -ShoulderL, NumLanes * LaneW + ShoulderR, MatAsphalt, ZAsphalt);
		B.Strip(Axis.Sub(Dec0 - 60.0, Dec1), NumLanes * LaneW, (NumLanes + 1) * LaneW + ShoulderR, MatAsphalt, ZAsphalt);
		B.Strip(Axis.Sub(Acc0, Acc1 + 60.0), NumLanes * LaneW, (NumLanes + 1) * LaneW + ShoulderR, MatAsphalt, ZAsphalt);
		for (const FPath* P : { &ExitRamp, &Service, &EntryRamp })
		{
			B.Strip(*P, -(LaneW * 0.5 + 1.0), LaneW * 0.5 + 1.5, MatAsphalt, ZAsphalt);
		}

		// ---- Marcas viales (8.2-IC, VM > 100) ----
		B.LineMark(Axis, 0.0, Lap, LineLane * 0.5 + 0.05, LineLane);                             // borde izquierdo
		for (int32 k = 1; k < NumLanes; ++k)
		{
			B.LineMark(Axis, 0.0, Lap, k * LaneW, LineLane, M11Dash, M11Gap);                  // M-1.1 entre carriles
		}
		const double EdgeR = NumLanes * LaneW - LineEdge * 0.5;
		B.LineMark(Axis, 0.0, Dec0 - 60.0, EdgeR, LineEdge);                                   // borde derecho
		B.LineMark(Axis, Dec0 - 60.0, Dec1, NumLanes * LaneW, LineEdge, M17Dash, M17Gap);      // M-1.7 deceleracion
		B.LineMark(Axis, Dec1, Acc0, EdgeR, LineEdge);
		B.LineMark(Axis, Acc0, Acc1 + 60.0, NumLanes * LaneW, LineEdge, M17Dash, M17Gap);      // M-1.7 aceleracion
		B.LineMark(Axis, Acc1 + 60.0, Lap, EdgeR, LineEdge);
		B.LineMark(Axis, Dec0, Dec1, (NumLanes + 1) * LaneW - LineEdge * 0.5, LineEdge);       // borde exterior auxiliares
		B.LineMark(Axis, Acc0, Acc1, (NumLanes + 1) * LaneW - LineEdge * 0.5, LineEdge);
		for (const FPath* P : { &ExitRamp, &Service, &EntryRamp })
		{
			B.LineMark(*P, 0.0, P->Len(), -(LaneW * 0.5 - LineLane * 0.5), LineLane);
			B.LineMark(*P, 0.0, P->Len(), LaneW * 0.5 - LineLane * 0.5, LineLane);
		}

		// ---- Senalizacion (8.1-IC) ----
		const double Circ = 0.45;
		const FPath RightLaneAxis = Axis.Offset((NumLanes - 0.5) * LaneW);
		B.SignAlong(RightLaneAxis, Acc1 + 120.0, { TEXT("R-301_120") }, Circ);
		B.SignAlong(RightLaneAxis, Lap * 0.5 + Acc1 + 120.0, { TEXT("R-301_120") }, Circ);   // misma posicion en la recta superior
		B.SignAlong(ExitRamp, 20.0, { TEXT("R-301_60") }, Circ);

		B.Surface->Rebuild();

		// Trafico (perfil de autovia) y punto de vista: sobre la via de servicio, mirando la salida y la entrada.
		if (ATrafficCircuitPopulator* Pop = World->SpawnActor<ATrafficCircuitPopulator>(FVector::ZeroVector, FRotator::ZeroRotator, SP))
		{
			Pop->SetActorLabel(TEXT("Trafico"));
			Pop->SpeedProfile = ETrafficRoadSpeedProfile::Highway;
		}
		const FV2 ViewPos((SvcA.X + SvcB.X) * 0.5, ServiceY - 40.0);
		const FV2 LookAt((SvcA.X + SvcB.X) * 0.5, Axis.At(Dec0).Y);
		const FV2 Look = (LookAt - ViewPos).GetSafeNormal();
		const FVector LookU(Look.X, -Look.Y, 0.0);
		World->SpawnActor<APlayerStart>(U(ViewPos, 2500.f), FRotator(-20.f, FMath::RadiansToDegrees(FMath::Atan2(LookU.Y, LookU.X)), 0.f), SP);

		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
		const bool bSaved = SavePackageTo(Package, World, PackageName, FPackageName::GetMapPackageExtension());
		UE_LOG(LogTrafficCircuit, Display, TEXT("AutoviaES %s: %s (%d carriles, %d senales, %d franjas)"),
			bSaved ? TEXT("guardado") : TEXT("ERROR al guardar"), *Filename, B.AllRoads.Num(), B.SignCount, B.Surface->Strips.Num());
		World->DestroyWorld(false);
		return bSaved ? 0 : 1;
	}

	// Carril con puntos 3D en coordenadas de mundo (red importada): ya vienen remuestreados cada 2-4 m.
	ASplineRoad* W_SpawnLane(FBuilder& B, const TArray<FVector>& P, const FString& Label, float SpeedKmh, bool bClosed)
	{
		const FTransform T(FRotator::ZeroRotator, P[0]);
		ASplineRoad* Road = B.W->SpawnActorDeferred<ASplineRoad>(ASplineRoad::StaticClass(), T, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
		if (!Road) return nullptr;
		Road->SetActorLabel(Label);
		Road->LaneSide = ETrafficLaneSide::RightMost;
		Road->LaneSpeedLimitKmh = SpeedKmh;
		Road->bOverrideSpeedLimit = true;
		USplineComponent* S = Road->Spline;
		S->ClearSplinePoints(false);
		for (const FVector& V : P)
		{
			S->AddSplinePoint(V, ESplineCoordinateSpace::World, false);
		}
		S->SetClosedLoop(bClosed, false);
		S->UpdateSpline();
		B.AllRoads.Add(Road);
		return Road;
	}

	// Cambios hechos a mano en el modo Trafico del editor (trayectorias, conexiones, carriles nuevos y borrados): mandan sobre los
	// calculados. Se aplican al documento antes de construir nada.
	static void ApplyLaneEdits(const TSharedPtr<FJsonObject>& Doc, const FString& EditsPath)
	{
		FString Text;
		TSharedPtr<FJsonObject> E;
		if (!FFileHelper::LoadFileToString(Text, *EditsPath) || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), E) || !E)
		{
			return;
		}
		const auto Names = [&E](const TCHAR* Field)
		{
			TSet<FString> Out;
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			if (E->TryGetArrayField(Field, A))
			{
				for (const TSharedPtr<FJsonValue>& V : *A) { Out.Add(V->AsString()); }
			}
			return Out;
		};
		const TSet<FString> New = Names(TEXT("nuevos")), Gone = Names(TEXT("borrados"));
		TArray<TSharedPtr<FJsonValue>> Pieces;
		for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("piezas")))
		{
			if (!Gone.Contains(V->AsObject()->GetStringField(TEXT("id"))))
			{
				Pieces.Add(V);
			}
		}
		for (const FString& Id : New)
		{
			TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetStringField(TEXT("id"), Id);
			O->SetStringField(TEXT("lane"), Id);
			O->SetStringField(TEXT("role"), TEXT("mid"));
			O->SetStringField(TEXT("type"), TEXT("editor"));
			O->SetStringField(TEXT("name"), Id);
			O->SetStringField(TEXT("side"), TEXT("RightMost"));
			O->SetNumberField(TEXT("speed"), 50);
			O->SetNumberField(TEXT("width"), 350);
			O->SetNumberField(TEXT("index"), 0);
			O->SetNumberField(TEXT("edge_lanes"), 1);
			O->SetArrayField(TEXT("pts"), {});
			O->SetArrayField(TEXT("next"), {});
			O->SetArrayField(TEXT("next_w"), {});
			Pieces.Add(MakeShared<FJsonValueObject>(O));
		}
		int32 NPts = 0, NNext = 0, NProps = 0;
		const TSharedPtr<FJsonObject>* Pts = nullptr;
		const TSharedPtr<FJsonObject>* Next = nullptr;
		const TSharedPtr<FJsonObject>* Props = nullptr;
		E->TryGetObjectField(TEXT("pts"), Pts);
		E->TryGetObjectField(TEXT("next"), Next);
		E->TryGetObjectField(TEXT("props"), Props);
		const TSharedPtr<FJsonObject>* Merges = nullptr;
		E->TryGetObjectField(TEXT("incorporaciones"), Merges);
		const TSharedPtr<FJsonObject>* Sides = nullptr;
		E->TryGetObjectField(TEXT("vecinos"), Sides);
		for (const TSharedPtr<FJsonValue>& V : Pieces)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			const FString Id = O->GetStringField(TEXT("id"));
			const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
			const TSharedPtr<FJsonObject>* P = nullptr;
			if (Pts && (*Pts)->TryGetArrayField(Id, A))
			{
				O->SetArrayField(TEXT("pts"), *A);
				++NPts;
			}
			if (Next && (*Next)->TryGetArrayField(Id, A))
			{
				O->SetArrayField(TEXT("next"), *A);
				O->SetArrayField(TEXT("next_w"), {});
				++NNext;
			}
			if (Sides && (*Sides)->TryGetArrayField(Id, A) && A->Num() == 2)
			{
				const FString Left = (*A)[0]->AsString(), Right = (*A)[1]->AsString();
				if (Left.IsEmpty()) { O->RemoveField(TEXT("left")); } else { O->SetStringField(TEXT("left"), Left); }
				if (Right.IsEmpty()) { O->RemoveField(TEXT("right")); } else { O->SetStringField(TEXT("right"), Right); }
				O->SetStringField(TEXT("side"), Right.IsEmpty() ? TEXT("RightMost") : (Left.IsEmpty() ? TEXT("LeftMost") : TEXT("Middle")));
			}
			FString Merge;
			if (Merges && (*Merges)->TryGetStringField(Id, Merge))
			{
				if (Merge.IsEmpty()) { O->RemoveField(TEXT("merge_target")); }
				else { O->SetStringField(TEXT("merge_target"), Merge); }
			}
			if (Props && (*Props)->TryGetObjectField(Id, P))
			{
				O->SetNumberField(TEXT("speed"), (*P)->GetNumberField(TEXT("speed")));
				O->SetBoolField(TEXT("open_end"), (*P)->GetBoolField(TEXT("open_end")));
				++NProps;
			}
		}
		Doc->SetArrayField(TEXT("piezas"), Pieces);
		// Glorietas: carriles que se han desconectado de un anillo o conectado a otro.
		const TSharedPtr<FJsonObject>* In = nullptr;
		const TSharedPtr<FJsonObject>* OutRing = nullptr;
		const TSharedPtr<FJsonObject>* Routes = nullptr;
		E->TryGetObjectField(TEXT("glorieta_entradas"), In);
		E->TryGetObjectField(TEXT("glorieta_salidas"), OutRing);
		E->TryGetObjectField(TEXT("rutas"), Routes);
		for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("glorietas")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			const FString Ring = O->GetStringField(TEXT("ring"));
			TArray<TSharedPtr<FJsonValue>> Entries, Exits;
			for (const TSharedPtr<FJsonValue>& X : O->GetArrayField(TEXT("entries")))
			{
				FString To;
				const FString Lane = X->AsObject()->GetStringField(TEXT("lane"));
				if (!In || !(*In)->TryGetStringField(Lane, To) || To == Ring) { Entries.Add(X); }
			}
			for (const TSharedPtr<FJsonValue>& X : O->GetArrayField(TEXT("exits")))
			{
				FString To;
				if (!OutRing || !(*OutRing)->TryGetStringField(X->AsString(), To) || To == Ring) { Exits.Add(X); }
			}
			if (In)
			{
				for (const auto& KV : (*In)->Values)
				{
					const FString Lane(KV.Key);
					if (KV.Value->AsString() == Ring && !Entries.ContainsByPredicate([&Lane](const TSharedPtr<FJsonValue>& X) { return X->AsObject()->GetStringField(TEXT("lane")) == Lane; }))
					{
						TSharedPtr<FJsonObject> N = MakeShared<FJsonObject>();
						N->SetStringField(TEXT("lane"), Lane);
						N->SetNumberField(TEXT("stopline_cm"), 450);
						Entries.Add(MakeShared<FJsonValueObject>(N));
					}
				}
			}
			if (OutRing)
			{
				for (const auto& KV : (*OutRing)->Values)
				{
					const FString Lane(KV.Key);
					if (KV.Value->AsString() == Ring && !Exits.ContainsByPredicate([&Lane](const TSharedPtr<FJsonValue>& X) { return X->AsString() == Lane; }))
					{
						Exits.Add(MakeShared<FJsonValueString>(Lane));
					}
				}
			}
			O->SetArrayField(TEXT("entries"), Entries);
			O->SetArrayField(TEXT("exits"), Exits);
		}
		// Cruces: carriles que han dejado de serlo (ahora siguen o se incorporan sin control de paso).
		const TSet<FString> Free = Names(TEXT("sin_cruce"));
		if (Free.Num())
		{
			for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("cruces")))
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				TArray<TSharedPtr<FJsonValue>> Keep = O->GetArrayField(TEXT("entries"));
				Keep.RemoveAll([&Free](const TSharedPtr<FJsonValue>& X) { return Free.Contains(X->AsObject()->GetStringField(TEXT("lane"))); });
				O->SetArrayField(TEXT("entries"), Keep);
				Keep = O->GetArrayField(TEXT("exits"));
				Keep.RemoveAll([&Free](const TSharedPtr<FJsonValue>& X) { return Free.Contains(X->AsString()); });
				O->SetArrayField(TEXT("exits"), Keep);
				Keep = O->GetArrayField(TEXT("routes"));
				Keep.RemoveAll([&Free](const TSharedPtr<FJsonValue>& X) { return Free.Contains(X->AsArray()[0]->AsString()) || Free.Contains(X->AsArray()[1]->AsString()); });
				O->SetArrayField(TEXT("routes"), Keep);
			}
		}
		// Cruces: recorridos de las entradas cambiadas.
		if (Routes)
		{
			for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("cruces")))
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				TArray<TSharedPtr<FJsonValue>> Entries, NewRoutes;
				for (const TSharedPtr<FJsonValue>& X : O->GetArrayField(TEXT("routes")))
				{
					if (!(*Routes)->HasField(X->AsArray()[0]->AsString())) { NewRoutes.Add(X); }
				}
				for (const TSharedPtr<FJsonValue>& X : O->GetArrayField(TEXT("entries")))
				{
					const FString Lane = X->AsObject()->GetStringField(TEXT("lane"));
					const TArray<TSharedPtr<FJsonValue>>* To = nullptr;
					if (!(*Routes)->TryGetArrayField(Lane, To)) { Entries.Add(X); continue; }
					for (const TSharedPtr<FJsonValue>& T : *To)
					{
						TArray<TSharedPtr<FJsonValue>> Pair = { MakeShared<FJsonValueString>(Lane), T };
						NewRoutes.Add(MakeShared<FJsonValueArray>(Pair));
					}
					if (To->Num()) { Entries.Add(X); }
				}
				O->SetArrayField(TEXT("entries"), Entries);
				O->SetArrayField(TEXT("routes"), NewRoutes);
			}
		}
		UE_LOG(LogTrafficCircuit, Display, TEXT("Ediciones a mano: %d trayectorias, %d conexiones, %d datos, %d carriles nuevos, %d borrados"),
			NPts, NNext, NProps, New.Num(), Gone.Num());
	}

	// =====================================================================================
	// Red real importada (OSM -> SUMO -> Tools/OSMArtaza/red_a_ue.py): -OsmRed=<json> [-OsmMapa=/Game/...]
	// El JSON ya trae las piezas partidas (salida / tramo / acceso), anillos, controladores, superficie y entradas.
	// =====================================================================================
	static FVector JVec(const TSharedPtr<FJsonValue>& V)
	{
		const TArray<TSharedPtr<FJsonValue>>& A = V->AsArray();
		return FVector(A[0]->AsNumber(), A[1]->AsNumber(), A.Num() > 2 ? A[2]->AsNumber() : 0.0);
	}

	static TArray<FVector> JPts(const TSharedPtr<FJsonObject>& O, const TCHAR* Field)
	{
		TArray<FVector> Out;
		const TArray<TSharedPtr<FJsonValue>>* Arr = nullptr;
		if (O->TryGetArrayField(Field, Arr))
		{
			for (const TSharedPtr<FJsonValue>& V : *Arr)
			{
				Out.Add(JVec(V));
			}
		}
		return Out;
	}

	// bSoloTrafico: nivel para cargar ENCIMA de otro mapa (p.ej. el Subfluvial, con su terreno, cielo y luces): solo
	// carriles, cruces, glorietas y el repartidor de coches; sin suelo, sol, cielo ni PlayerStart.
	int32 BuildOsmLevel(FBuilder& B, UMaterialInterface* MAsfalto, UMaterialInterface* MMarca, UMaterialInterface* MCesped,
		const FString& JsonPath, const FString& PackageName, bool bSoloTrafico = false)
	{
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *JsonPath))
		{
			UE_LOG(LogTrafficCircuit, Error, TEXT("OSM: no se puede leer %s"), *JsonPath);
			return 1;
		}
		TSharedPtr<FJsonObject> Doc;
		{
			TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
			FJsonSerializer::Deserialize(Reader, Doc);
		}
		if (!Doc.IsValid())
		{
			UE_LOG(LogTrafficCircuit, Error, TEXT("OSM: JSON no valido"));
			return 1;
		}

		// ---- Mundo ----
		{
			const FString Existing = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
			if (IFileManager::Get().FileExists(*Existing))
			{
				IFileManager::Get().Delete(*Existing, false, true);
			}
		}
		UPackage* Package = CreatePackage(*PackageName);
		Package->FullyLoad();
		UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false, FName(*FPackageName::GetShortName(PackageName)), Package);
		if (!World)
		{
			return 1;
		}
		World->SetFlags(RF_Public | RF_Standalone);
		if (AWorldSettings* WS = World->GetWorldSettings())
		{
			WS->DefaultGameMode = AGameModeBase::StaticClass();
		}
		B.W = World;
		FActorSpawnParameters SP;
		SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

		// Fondo solo visual bajo el suelo con colision (cuadricula de cesped del JSON, con huecos en las trincheras de
		// las vias que bajan de cota): las vias hundidas se ven como trincheras.
		const TArray<TSharedPtr<FJsonValue>>& BBox = Doc->GetArrayField(TEXT("bbox"));
		const double X0 = BBox[0]->AsNumber(), Y0 = BBox[1]->AsNumber(), X1 = BBox[2]->AsNumber(), Y1 = BBox[3]->AsNumber();
		if (UStaticMesh* Cube = bSoloTrafico ? nullptr : LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
		{
			AStaticMeshActor* Ground = World->SpawnActor<AStaticMeshActor>(FVector((X0 + X1) * 0.5, (Y0 + Y1) * 0.5, -950.f), FRotator::ZeroRotator, SP);
			Ground->SetActorLabel(TEXT("Suelo"));
			UStaticMeshComponent* SMC = Ground->GetStaticMeshComponent();
			SMC->SetMobility(EComponentMobility::Movable);
			SMC->SetStaticMesh(Cube);
			SMC->SetWorldScale3D(FVector(float((X1 - X0) / 100.0 + 40.0), float((Y1 - Y0) / 100.0 + 40.0), 1.f));
			SMC->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			if (MCesped) SMC->SetMaterial(0, MCesped);
		}
		if (ADirectionalLight* Sun = bSoloTrafico ? nullptr : World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-42.f, 35.f, 0.f), SP))
		{
			if (UDirectionalLightComponent* DLC = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
			{
				DLC->SetMobility(EComponentMobility::Movable);
				DLC->SetAtmosphereSunLight(true);
				DLC->SetIntensity(10.f);
			}
		}
		if (UClass* SkyAtmoClass = bSoloTrafico ? nullptr : FindObject<UClass>(nullptr, TEXT("/Script/Engine.SkyAtmosphere")))
		{
			World->SpawnActor(SkyAtmoClass, &FTransform::Identity, SP);
		}
		if (ASkyLight* Sky = bSoloTrafico ? nullptr : World->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, SP))
		{
			if (USkyLightComponent* SLC = Sky->GetLightComponent())
			{
				SLC->SetMobility(EComponentMobility::Movable);
				SLC->bRealTimeCapture = true;
			}
		}

		// ---- Superficie (con colision en el asfalto) ----
		B.Surface = World->SpawnActor<ATrafficRoadSurfaceActor>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
		B.Surface->SetActorLabel(TEXT("Calzada"));
		B.Surface->Materials = { MAsfalto, MMarca, MAsfalto, MCesped ? MCesped : MAsfalto };
		B.Surface->bDrivableCollision = !bSoloTrafico;
		{
			const TSharedPtr<FJsonObject> Surf = Doc->GetObjectField(TEXT("superficie"));
			for (const TSharedPtr<FJsonValue>& V : Surf->GetArrayField(TEXT("strips")))
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				FTrafficRoadStrip S;
				S.Left = JPts(O, TEXT("l"));
				S.Right = JPts(O, TEXT("r"));
				S.Material = (int32)O->GetNumberField(TEXT("mat"));
				if (S.Left.Num() >= 2 && S.Left.Num() == S.Right.Num())
				{
					B.Surface->Strips.Add(MoveTemp(S));
				}
			}
			for (const TSharedPtr<FJsonValue>& V : Surf->GetArrayField(TEXT("fans")))
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				FTrafficRoadFan F;
				F.Center = JVec(O->GetField<EJson::Array>(TEXT("c")));
				F.Ring = JPts(O, TEXT("ring"));
				F.bClosed = true;
				F.Material = (int32)O->GetNumberField(TEXT("mat"));
				if (F.Ring.Num() >= 3)
				{
					// 2 cm por encima de los carriles para no parpadear donde se solapan.
					F.Center.Z += 2.f;
					for (FVector& P : F.Ring)
					{
						P.Z += 2.f;
					}
					B.Surface->Fans.Add(MoveTemp(F));
				}
			}
		}

		// ---- Carriles ----
		TMap<FString, ASplineRoad*> Road;
		TMap<FString, TSharedPtr<FJsonObject>> PieceJson;
		ApplyLaneEdits(Doc, FPaths::GetPath(JsonPath) / TEXT("ediciones_carriles.json"));
		for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("piezas")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			const FString Id = O->GetStringField(TEXT("id"));
			TArray<FVector> P = JPts(O, TEXT("pts"));
			if (P.Num() < 2)
			{
				continue;
			}
			const bool bClosed = O->HasField(TEXT("closed")) && O->GetBoolField(TEXT("closed"));
			ASplineRoad* R = W_SpawnLane(B, P, Id, (float)O->GetNumberField(TEXT("speed")), bClosed);
			if (!R)
			{
				continue;
			}
			const FString Side = O->GetStringField(TEXT("side"));
			R->LaneSide = Side == TEXT("LeftMost") ? ETrafficLaneSide::LeftMost
				: (Side == TEXT("Middle") ? ETrafficLaneSide::Middle : ETrafficLaneSide::RightMost);
			Road.Add(Id, R);
			PieceJson.Add(Id, O);
		}
		auto Get = [&](const FString& Id) -> ASplineRoad* { ASplineRoad** R = Road.Find(Id); return R ? *R : nullptr; };

		int32 Merges = 0;
		for (const TPair<FString, TSharedPtr<FJsonObject>>& KV : PieceJson)
		{
			ASplineRoad* R = Road[KV.Key];
			const TSharedPtr<FJsonObject>& O = KV.Value;
			const TArray<TSharedPtr<FJsonValue>>& Next = O->GetArrayField(TEXT("next"));
			const TArray<TSharedPtr<FJsonValue>>& NextW = O->GetArrayField(TEXT("next_w"));
			const bool bWeights = NextW.Num() == Next.Num();
			for (int32 i = 0; i < Next.Num(); ++i)
			{
				if (ASplineRoad* N = Get(Next[i]->AsString()))
				{
					R->NextRoads.Add(N);
					if (bWeights)
					{
						R->NextRoadWeights.Add((float)NextW[i]->AsNumber());
					}
				}
			}
			if (R->NextRoadWeights.Num() != R->NextRoads.Num())
			{
				R->NextRoadWeights.Reset();
			}
			FString S;
			if (O->TryGetStringField(TEXT("left"), S)) R->LeftParallel = Get(S);
			if (O->TryGetStringField(TEXT("right"), S)) R->RightParallel = Get(S);
			bool bOpen = false;
			if (O->TryGetBoolField(TEXT("open_end"), bOpen) && bOpen)
			{
				R->bOpenEnd = true;
			}
			if (O->TryGetStringField(TEXT("merge_target"), S))
			{
				if (ASplineRoad* T = Get(S))
				{
					R->bIsForcedMergeLane = true;
					R->MergeTargetLane = T;
					R->LeftParallel = T;
					R->MergeDecisionStartCm = R->Spline->GetSplineLength();
					++Merges;
				}
			}
		}

		// ---- Cruces ----
		int32 NumInter = 0;
		for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("cruces")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			const FVector C = JVec(O->GetField<EJson::Array>(TEXT("center")));
			ATrafficIntersectionController* TI = World->SpawnActor<ATrafficIntersectionController>(C + FVector(0, 0, 300.f), FRotator::ZeroRotator, SP);
			TI->SetActorLabel(O->GetStringField(TEXT("id")));
			TI->StopLineDistanceCm = 50.f;
			TI->bOnlyOneCarInsideAtATime = false;
			TI->bAlwaysSignedMode = true;
			for (const TSharedPtr<FJsonValue>& E : O->GetArrayField(TEXT("entries")))
			{
				const TSharedPtr<FJsonObject> EO = E->AsObject();
				ASplineRoad* A = Get(EO->GetStringField(TEXT("lane")));
				if (!A) continue;
				const FString Rule = EO->GetStringField(TEXT("rule"));
				A->bIsIntersectionApproach = true;
				A->IntersectionController = TI;
				A->ApproachRule = Rule == TEXT("Priority") ? ETrafficApproachRule::Priority
					: Rule == TEXT("Yield") ? ETrafficApproachRule::Yield
					: Rule == TEXT("Stop") ? ETrafficApproachRule::Stop : ETrafficApproachRule::Default;
				if (A->ApproachRule != ETrafficApproachRule::Priority)
				{
					A->IntersectionDecisionStartCm = 6000.f;
				}
				TI->EntryLanes.AddUnique(A);
			}
			for (const TSharedPtr<FJsonValue>& E : O->GetArrayField(TEXT("exits")))
			{
				if (ASplineRoad* X = Get(E->AsString()))
				{
					X->bIsIntersectionExit = true;
					X->IntersectionController = TI;
					TI->ExitLanes.AddUnique(X);
				}
			}
			for (const TSharedPtr<FJsonValue>& E : O->GetArrayField(TEXT("routes")))
			{
				const TArray<TSharedPtr<FJsonValue>>& Pair = E->AsArray();
				ASplineRoad* A = Get(Pair[0]->AsString());
				ASplineRoad* X = Get(Pair[1]->AsString());
				if (A && X)
				{
					FIntersectionLaneRoute Rt;
					Rt.EntryLane = A;
					Rt.ExitLane = X;
					if (Pair.Num() > 2 && Pair[2]->Type == EJson::Array)
					{
						for (const TSharedPtr<FJsonValue>& Q : Pair[2]->AsArray())
						{
							Rt.PathPoints.Add(JVec(Q));
						}
					}
					TI->AllowedRoutes.Add(Rt);
				}
			}
			++NumInter;
		}

		// ---- Glorietas ----
		int32 NumRb = 0;
		TMap<FString, ATrafficRoundaboutController*> RbById;
		TArray<TPair<ATrafficRoundaboutController*, TSharedPtr<FJsonObject>>> RbLinks;
		for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("glorietas")))
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			ASplineRoad* Ring = Get(O->GetStringField(TEXT("ring")));
			if (!Ring) continue;
			FVector C = FVector::ZeroVector;
			const int32 N = Ring->Spline->GetNumberOfSplinePoints();
			for (int32 i = 0; i < N; ++i)
			{
				C += Ring->Spline->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::World);
			}
			C /= FMath::Max(1, N);
			ATrafficRoundaboutController* RB = World->SpawnActor<ATrafficRoundaboutController>(C + FVector(0, 0, 300.f), FRotator::ZeroRotator, SP);
			RB->SetActorLabel(O->GetStringField(TEXT("id")));
			RbById.Add(O->GetStringField(TEXT("id")), RB);
			RbLinks.Add({ RB, O });
			RB->RingLane = Ring;
			// Distancias de reserva y huecos pensadas para la glorieta del circuito (r = 19 m): en minirrotondas
			// (r = 8-12 m) la reserva cubria medio anillo y las entradas se bloqueaban entre si.
			{
				const float Rm = (float)O->GetNumberField(TEXT("radius_m"));
				const float K = FMath::Clamp(Rm / 19.f, 0.4f, 1.f);
				RB->EntryGrantedReservationRadiusCm *= K;
				RB->EntryActiveReservationRadiusCm *= K;
				RB->EntryReservationCm *= K;
				RB->MinEntryGapFrontCm *= K;
				RB->MinEntryGapBackCm *= K;
				RB->RingSpacingPerCarCm *= FMath::Max(K, 0.6f);
				// Hueco critico algo menor en anillos pequenos (se circula a 15-20 km/h): 4,5 s en una minirrotonda de 8 m
				// de radio con 5 entradas casi nunca se encontraba.
				RB->EntryCriticalGapSec *= FMath::Clamp(Rm / 19.f, 0.75f, 1.f);
			}
			Ring->bIsRoundaboutRing = true;
			Ring->RoundaboutController = RB;
			auto RingS = [&](const FVector& P)
			{
				const float Key = Ring->Spline->FindInputKeyClosestToWorldLocation(P);
				return Ring->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
			};
			for (const TSharedPtr<FJsonValue>& E : O->GetArrayField(TEXT("entries")))
			{
				const TSharedPtr<FJsonObject> EO = E->AsObject();
				ASplineRoad* A = Get(EO->GetStringField(TEXT("lane")));
				if (!A) continue;
				A->bIsRoundaboutApproach = true;
				A->RoundaboutController = RB;
				A->NextRoads = { Ring };
				A->NextRoadWeights.Reset();
				A->RoundaboutStopLineDistanceCm = (float)EO->GetNumberField(TEXT("stopline_cm"));
				// El coche registra la peticion de entrada a menos de RoundaboutDecisionStartCm del final del acceso (22 m
				// por defecto). En glorietas grandes la curva de enlace pone la linea de ceda a 20-28 m de ese final: el
				// primero se paraba en la linea sin haber pedido paso nunca y el acceso quedaba bloqueado.
				A->RoundaboutDecisionStartCm = FMath::Max(A->RoundaboutDecisionStartCm, A->RoundaboutStopLineDistanceCm + 3000.f);
				RB->EntryGrantMaxDistanceCm = FMath::Max(RB->EntryGrantMaxDistanceCm, A->RoundaboutStopLineDistanceCm + 350.f);
				FRoundaboutEntry En;
				En.ApproachLane = A;
				En.EntrySOnRing = RingS(A->Spline->GetLocationAtSplinePoint(A->Spline->GetNumberOfSplinePoints() - 1, ESplineCoordinateSpace::World));
				RB->Entries.Add(En);
			}
			// Pesos de las salidas (opcional): {"carril": peso}; el generador los pone segun los carriles de cada ramal.
			const TSharedPtr<FJsonObject>* ExitWeights = nullptr;
			O->TryGetObjectField(TEXT("exit_weights"), ExitWeights);
			for (const TSharedPtr<FJsonValue>& E : O->GetArrayField(TEXT("exits")))
			{
				ASplineRoad* X = Get(E->AsString());
				if (!X) continue;
				X->bIsRoundaboutExit = true;
				X->RoundaboutController = RB;
				FRoundaboutExit Ex;
				Ex.ExitLane = X;
				Ex.ExitSOnRing = RingS(X->Spline->GetLocationAtSplinePoint(0, ESplineCoordinateSpace::World));
				double W = 1.0;
				if (ExitWeights && (*ExitWeights)->TryGetNumberField(E->AsString(), W))
				{
					Ex.Weight = (float)W;
				}
				RB->Exits.Add(Ex);
			}
			++NumRb;
		}

		// Glorietas de varios carriles: carril interior -> exterior (salidas) y anillos que se cruzan al entrar.
		int32 MultiLane = 0;
		for (const TPair<ATrafficRoundaboutController*, TSharedPtr<FJsonObject>>& L : RbLinks)
		{
			FString OuterId;
			if (L.Value->TryGetStringField(TEXT("outer"), OuterId))
			{
				if (ATrafficRoundaboutController** Outer = RbById.Find(OuterId))
				{
					L.Key->OuterRing = *Outer;
					++MultiLane;
				}
			}
			const TArray<TSharedPtr<FJsonValue>>* Yield = nullptr;
			if (L.Value->TryGetArrayField(TEXT("yield_to"), Yield))
			{
				for (const TSharedPtr<FJsonValue>& Y : *Yield)
				{
					if (ATrafficRoundaboutController** Other = RbById.Find(Y->AsString()))
					{
						L.Key->YieldToRings.Add(*Other);
					}
				}
			}
		}
		UE_LOG(LogTrafficCircuit, Display, TEXT("OSM: %d carriles interiores de glorieta enlazados a su exterior"), MultiLane);

		for (ASplineRoad* R : B.AllRoads)
		{
			R->FinishSpawning(R->GetActorTransform());
		}
		B.Surface->Rebuild();

		// ---- Trafico: reparto inicial + entradas en el borde ----
		if (ATrafficCircuitPopulator* Pop = World->SpawnActor<ATrafficCircuitPopulator>(FVector::ZeroVector, FRotator::ZeroRotator, SP))
		{
			Pop->SetActorLabel(TEXT("Trafico"));
			Pop->NumCars = 120;
			// Cada coche se repite segun su peso: el populador elige al azar (los Tourism/Van antiguos vuelcan y no salen).
			for (const FTrafficFleetEntry& E : TrafficFleet)
			{
				for (int32 i = 0; i < E.Weight; ++i)
				{
					Pop->CarClasses.Add(TSoftClassPtr<ATrafficCar>(FSoftObjectPath(FString::Printf(
						TEXT("/Game/TrafficSystem/Blueprints/Vehicle/BP_TrafficCar_%s.BP_TrafficCar_%s_C"), E.Name, E.Name))));
				}
			}
			Pop->MaxOpenNetworkCars = 450;
			for (const TSharedPtr<FJsonValue>& V : Doc->GetArrayField(TEXT("entradas")))
			{
				const TSharedPtr<FJsonObject> O = V->AsObject();
				if (ASplineRoad* L = Get(O->GetStringField(TEXT("lane"))))
				{
					FTrafficCircuitSource Src;
					Src.Lane = L;
					Src.VehPerHour = (float)O->GetNumberField(TEXT("vph"));
					Pop->Sources.Add(Src);
				}
			}
		}
		if (!bSoloTrafico)
		{
			const FVector View = JVec(Doc->GetField<EJson::Array>(TEXT("vista")));
			World->SpawnActor<APlayerStart>(View + FVector(-9000.f, 9000.f, 9000.f), FRotator(-40.f, -45.f, 0.f), SP);
		}

		const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
		const bool bSaved = SavePackageTo(Package, World, PackageName, FPackageName::GetMapPackageExtension());
		UE_LOG(LogTrafficCircuit, Display, TEXT("OSM %s: %s (%d carriles, %d cruces, %d glorietas, %d incorporaciones, %d franjas, %d abanicos)"),
			bSaved ? TEXT("guardado") : TEXT("ERROR al guardar"), *Filename, B.AllRoads.Num(), NumInter, NumRb, Merges,
			B.Surface->Strips.Num(), B.Surface->Fans.Num());
		World->DestroyWorld(false);
		return bSaved ? 0 : 1;
	}
}
#endif

int32 UTrafficCircuitMapCommandlet::Main(const FString& Params)
{
#if !WITH_EDITOR
	return 1;
#else
	using namespace CircuitES;

	// Red para cargar encima de otro mapa (Subfluvial): -OsmRed=red.json -OsmMapa=/Game/... -SoloTrafico
	{
		FString RedJson;
		if (FParse::Param(*Params, TEXT("SoloTrafico")) && FParse::Value(*Params, TEXT("OsmRed="), RedJson))
		{
			FString Pkg = TEXT("/Game/TrafficSystem/Subfluvial/TraficoSubfluvial");
			FParse::Value(*Params, TEXT("OsmMapa="), Pkg);
			FBuilder BS;
			return BuildOsmLevel(BS, nullptr, nullptr, nullptr, RedJson, Pkg, true);
		}
	}

	const FString Tools = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Tools/CircuitoES/out"));
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *(Tools / TEXT("senales.json"))))
	{
		UE_LOG(LogTrafficCircuit, Error, TEXT("Falta %s/senales.json: ejecuta antes exportar_senales.py"), *Tools);
		return 1;
	}

	auto LoadMat = [](const TCHAR* Name) -> UMaterialInterface*
	{
		return LoadObject<UMaterialInterface>(nullptr, *FString::Printf(TEXT("/Game/TrafficSystem/Circuito/Materiales/%s.%s"), Name, Name));
	};
	UMaterialInterface* MCara = LoadMat(TEXT("M_SenalCara"));
	UMaterialInterface* MGalv = LoadMat(TEXT("M_Galvanizado"));
	UMaterialInterface* MAsfalto = LoadMat(TEXT("M_Asfalto"));
	UMaterialInterface* MMarca = LoadMat(TEXT("M_MarcaVial"));
	UMaterialInterface* MBordillo = LoadMat(TEXT("M_Bordillo"));
	UMaterialInterface* MCesped = LoadMat(TEXT("M_Cesped"));
	if (!MCara || !MAsfalto || !MMarca)
	{
		UE_LOG(LogTrafficCircuit, Error, TEXT("Faltan los materiales base: ejecuta antes importar_ue.py"));
		return 1;
	}

	FBuilder B;
	B.Galv = MGalv;
	{
		TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		FJsonSerializer::Deserialize(Reader, B.SignMeta);
	}
	if (!B.SignMeta.IsValid())
	{
		UE_LOG(LogTrafficCircuit, Error, TEXT("senales.json no valido"));
		return 1;
	}
	for (const TPair<FString, TSharedPtr<FJsonValue>>& KV : B.SignMeta->Values)
	{
		const FString Png = Tools / KV.Value->AsObject()->GetStringField(TEXT("png"));
		if (UTexture2D* Tex = ImportPng(Png, TEXT("T_") + KV.Key))
		{
			B.SignMaterials.Add(KV.Key, MakeSignMaterial(MCara, Tex, TEXT("MI_Senal_") + KV.Key));
		}
	}

	// Red real importada de OSM (ver Tools/OSMArtaza).
	FString OsmJson;
	if (FParse::Value(*Params, TEXT("OsmRed="), OsmJson))
	{
		FString Pkg = TEXT("/Game/TrafficSystem/Artaza/ArtazaOSM");
		FParse::Value(*Params, TEXT("OsmMapa="), Pkg);
		return BuildOsmLevel(B, MAsfalto, MMarca, MCesped, OsmJson, Pkg);
	}

	// Autovia de pruebas: otro nivel (AutoviaES) con los mismos materiales y senales.
	if (FParse::Param(*Params, TEXT("Autovia")))
	{
		return BuildAutoviaLevel(B, MAsfalto, MMarca, MBordillo, MCesped);
	}

	// ---- Mundo ----
	const FString PackageName = TEXT("/Game/TrafficSystem/Circuito/CircuitoES");
	{
		// Regenerar desde cero: si el .umap existe, crear el mundo encima falla (WorldSettings duplicado).
		const FString Existing = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
		if (IFileManager::Get().FileExists(*Existing))
		{
			IFileManager::Get().Delete(*Existing, false, true);
		}
	}
	UPackage* Package = CreatePackage(*PackageName);
	Package->FullyLoad();
	UWorld* World = UWorld::CreateWorld(EWorldType::Editor, false, FName(TEXT("CircuitoES")), Package);
	if (!World)
	{
		return 1;
	}
	World->SetFlags(RF_Public | RF_Standalone);
	if (AWorldSettings* WS = World->GetWorldSettings())
	{
		WS->DefaultGameMode = AGameModeBase::StaticClass();
	}
	B.W = World;

	FActorSpawnParameters SP;
	SP.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;

	// Suelo (colision, los coches ruedan sobre el) e iluminacion.
	if (UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
	{
		AStaticMeshActor* Ground = World->SpawnActor<AStaticMeshActor>(FVector(0.f, 0.f, -50.f), FRotator::ZeroRotator, SP);
		Ground->SetActorLabel(TEXT("Suelo"));
		UStaticMeshComponent* SMC = Ground->GetStaticMeshComponent();
		SMC->SetMobility(EComponentMobility::Movable);
		SMC->SetStaticMesh(Cube);
		SMC->SetWorldScale3D(FVector(1400.f, 1000.f, 1.f));
		SMC->SetCollisionProfileName(TEXT("BlockAll"));
		if (MCesped) SMC->SetMaterial(0, MCesped);
	}
	if (ADirectionalLight* Sun = World->SpawnActor<ADirectionalLight>(FVector::ZeroVector, FRotator(-42.f, 35.f, 0.f), SP))
	{
		if (UDirectionalLightComponent* DLC = Cast<UDirectionalLightComponent>(Sun->GetLightComponent()))
		{
			DLC->SetMobility(EComponentMobility::Movable);
			DLC->SetAtmosphereSunLight(true);
			DLC->SetIntensity(10.f);
		}
	}
	if (UClass* SkyAtmoClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.SkyAtmosphere")))
	{
		World->SpawnActor(SkyAtmoClass, &FTransform::Identity, SP);
	}
	if (ASkyLight* Sky = World->SpawnActor<ASkyLight>(FVector::ZeroVector, FRotator::ZeroRotator, SP))
	{
		if (USkyLightComponent* SLC = Sky->GetLightComponent())
		{
			SLC->SetMobility(EComponentMobility::Movable);
			SLC->bRealTimeCapture = true;
		}
	}

	B.Surface = World->SpawnActor<ATrafficRoadSurfaceActor>(FVector::ZeroVector, FRotator::ZeroRotator, SP);
	B.Surface->SetActorLabel(TEXT("Calzada"));
	B.Surface->Materials = { MAsfalto, MMarca, MBordillo ? MBordillo : MAsfalto, MCesped ? MCesped : MAsfalto };

	// ---- Geometria ----
	const FPath Loop = BuildLoop();
	const double CornerLen = ClothL + CornerR * UE_HALF_PI;
	const double STopMid = StraightH + StraightV + 2.0 * CornerLen;
	const double Ly = -Loop.P[0].Y;
	const FV2 G(0.0, -Ly);          // centro de la glorieta
	const FV2 T(0.0, Ly);           // centro del cruce en T

	const FPath C1 = Loop.Sub(LegR, STopMid - TBox);                 // glorieta (ramal E) -> T (brazo E)
	const FPath C2 = Loop.Sub(STopMid + TBox, Loop.Len() - LegR);    // T (brazo O) -> glorieta (ramal O)
	const FPath C3 = Line(G + FV2(0, LegR), T - FV2(0, MinorApproachEnd)); // glorieta (ramal N) -> T

	double MaxX = 0.0;
	for (const FV2& p : Loop.P) { MaxX = FMath::Max(MaxX, p.X); }
	UE_LOG(LogTrafficCircuit, Display, TEXT("Circuito: %.0f x %.0f m, eje exterior %.0f m"), 2.0 * MaxX, 2.0 * Ly, Loop.Len());

	// Ramales de la glorieta: angulo del eje (hacia fuera), conectores de entrada y salida.
	struct FLeg { double Phi; FPath Entry; FPath Exit; double EntryRingDeg; double ExitRingDeg; };
	auto MakeLeg = [&](double Phi)
	{
		FLeg L;
		L.Phi = Phi;
		const FV2 Uo = Polar(1.0, Phi);
		const FV2 In = -Uo;
		L.EntryRingDeg = Phi + EntryDeg;
		L.ExitRingDeg = Phi - EntryDeg;
		const FV2 Pa = G + Uo * LegR + RightOf(In) * HalfLane;
		const FV2 Pe = G + Polar(RRing, L.EntryRingDeg);
		const double De = FV2::Distance(Pa, Pe);
		L.Entry = Cubic(Pa, In, Pe, TangentCCW(L.EntryRingDeg), 0.45 * De, 0.35 * De);
		const FV2 Px = G + Polar(RRing, L.ExitRingDeg);
		const FV2 P2 = G + Uo * LegR + RightOf(Uo) * HalfLane;
		const double Dx = FV2::Distance(Px, P2);
		L.Exit = Cubic(Px, TangentCCW(L.ExitRingDeg), P2, Uo, 0.35 * Dx, 0.45 * Dx);
		return L;
	};
	const FLeg LegW = MakeLeg(180.0), LegE = MakeLeg(0.0), LegN = MakeLeg(90.0);

	// Carriles completos por sentido.
	const FPath D1 = FPath::Concat(LegE.Exit, C1.Offset(HalfLane));                          // glorieta -> T (llega rumbo oeste)
	const FPath D2 = FPath::Concat(C1.Offset(-HalfLane).Reversed(), LegE.Entry);             // T (sale rumbo este) -> glorieta
	const FPath D3 = FPath::Concat(C2.Offset(HalfLane), LegW.Entry);                         // T (sale rumbo oeste) -> glorieta
	const FPath D4 = FPath::Concat(LegW.Exit, C2.Offset(-HalfLane).Reversed());              // glorieta -> T (llega rumbo este)
	const FPath D5 = FPath::Concat(LegN.Exit, C3.Offset(HalfLane));                          // glorieta -> T (secundaria, ceda)
	const FPath C3s = C3.Sub(0.0, C3.Len() - (MinorExitStart - MinorApproachEnd));
	const FPath D6 = FPath::Concat(C3s.Offset(-HalfLane).Reversed(), LegN.Entry);            // T -> glorieta

	ASplineRoad *R1x, *R1m, *R1a, *R2x, *R2m, *R2a, *R3x, *R3m, *R3a, *R4x, *R4m, *R4a, *R5x, *R5m, *R5a, *R6x, *R6m, *R6a;
	B.Chain(D1, TEXT("Exterior_GlorietaE_a_T"), LegE.Exit.Len() + ExitStubLen, ApproachLen, R1x, R1m, R1a);
	B.Chain(D2, TEXT("Exterior_T_a_GlorietaE"), ExitStubLen, ApproachLen + LegE.Entry.Len(), R2x, R2m, R2a);
	B.Chain(D3, TEXT("Exterior_T_a_GlorietaO"), ExitStubLen, ApproachLen + LegW.Entry.Len(), R3x, R3m, R3a);
	B.Chain(D4, TEXT("Exterior_GlorietaO_a_T"), LegW.Exit.Len() + ExitStubLen, ApproachLen, R4x, R4m, R4a);
	B.Chain(D5, TEXT("Transversal_Glorieta_a_T"), LegN.Exit.Len() + ExitStubLen, ApproachLen, R5x, R5m, R5a);
	B.Chain(D6, TEXT("Transversal_T_a_Glorieta"), ExitStubLen, ApproachLen + LegN.Entry.Len(), R6x, R6m, R6a);

	// ---- Glorieta ----
	FPath RingPath;
	for (int32 k = 0; k <= 72; ++k)
	{
		RingPath.P.Add(G + Polar(RRing, -90.0 + 5.0 * k));
	}
	RingPath.Finalize();
	ASplineRoad* Ring = B.Lane(RingPath, TEXT("Glorieta_Anillo"), 30.f, true);

	ATrafficRoundaboutController* RB = World->SpawnActor<ATrafficRoundaboutController>(U(G, 300.f), FRotator::ZeroRotator, SP);
	RB->SetActorLabel(TEXT("Glorieta_Controlador"));
	RB->RingLane = Ring;
	Ring->bIsRoundaboutRing = true;
	Ring->RoundaboutController = RB;

	auto RingS = [&](double Deg)
	{
		const float Key = Ring->Spline->FindInputKeyClosestToWorldLocation(U(G + Polar(RRing, Deg)));
		return Ring->Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
	};
	auto SetupEntry = [&](ASplineRoad* Approach, const FLeg& L)
	{
		Approach->bIsRoundaboutApproach = true;
		Approach->RoundaboutController = RB;
		Approach->NextRoads = { Ring };
		// Distancia del final del acceso (eje del anillo) a la linea de ceda + medio coche.
		const FPath& E = L.Entry;
		const double SLine = E.SAtRadius(G, YieldR);
		Approach->RoundaboutStopLineDistanceCm = float(((SLine >= 0.0 ? E.Len() - SLine : 4.0) + 2.5) * 100.0);
		FRoundaboutEntry En;
		En.ApproachLane = Approach;
		En.EntrySOnRing = RingS(L.EntryRingDeg);
		RB->Entries.Add(En);
	};
	auto SetupExit = [&](ASplineRoad* Exit, const FLeg& L)
	{
		Exit->bIsRoundaboutExit = true;
		Exit->RoundaboutController = RB;
		FRoundaboutExit Ex;
		Ex.ExitLane = Exit;
		Ex.ExitSOnRing = RingS(L.ExitRingDeg);
		RB->Exits.Add(Ex);
	};
	SetupEntry(R3a, LegW); SetupEntry(R2a, LegE); SetupEntry(R6a, LegN);
	// El controlador solo concede la entrada a coches a menos de EntryGrantMaxDistanceCm del final
	// del acceso: aqui el final esta en el eje del anillo y la linea de ceda 6-8 m antes.
	for (const ASplineRoad* A : { R3a, R2a, R6a })
	{
		RB->EntryGrantMaxDistanceCm = FMath::Max(RB->EntryGrantMaxDistanceCm, A->RoundaboutStopLineDistanceCm + 350.f);
	}
	SetupExit(R4x, LegW); SetupExit(R1x, LegE); SetupExit(R5x, LegN);

	// ---- Cruce en T (via exterior con prioridad, transversal con ceda el paso) ----
	ATrafficIntersectionController* TI = World->SpawnActor<ATrafficIntersectionController>(U(T, 300.f), FRotator::ZeroRotator, SP);
	TI->SetActorLabel(TEXT("CruceT_Controlador"));
	TI->StopLineDistanceCm = 50.f;
	TI->bOnlyOneCarInsideAtATime = false;
	ASplineRoad* EntWB = R1a; ASplineRoad* EntEB = R4a; ASplineRoad* EntNB = R5a;
	ASplineRoad* ExWB = R3x;  ASplineRoad* ExEB = R2x;  ASplineRoad* ExSB = R6x;
	for (ASplineRoad* E : { EntWB, EntEB, EntNB })
	{
		E->bIsIntersectionApproach = true;
		E->IntersectionController = TI;
	}
	EntWB->ApproachRule = ETrafficApproachRule::Priority;
	EntEB->ApproachRule = ETrafficApproachRule::Priority;
	EntNB->ApproachRule = ETrafficApproachRule::Yield;
	EntNB->IntersectionDecisionStartCm = 6000.f; // se registra y empieza a frenar con margen
	for (ASplineRoad* X : { ExWB, ExEB, ExSB })
	{
		X->bIsIntersectionExit = true;
		X->IntersectionController = TI;
	}
	EntWB->NextRoads = { ExWB, ExSB };
	EntEB->NextRoads = { ExEB, ExSB };
	EntNB->NextRoads = { ExEB, ExWB };
	TI->EntryLanes = { EntWB, EntEB, EntNB };
	TI->ExitLanes = { ExWB, ExEB, ExSB };
	auto Route = [&](ASplineRoad* A, ASplineRoad* Bx)
	{
		FIntersectionLaneRoute R;
		R.EntryLane = A;
		R.ExitLane = Bx;
		TI->AllowedRoutes.Add(R);
	};
	Route(EntWB, ExWB); Route(EntWB, ExSB);
	Route(EntEB, ExEB); Route(EntEB, ExSB);
	Route(EntNB, ExEB); Route(EntNB, ExWB);

	// Cierre del grafo: tramos -> accesos ya enlazados en Chain; salidas de la T -> tramos.
	R2x->NextRoads = { R2m }; R3x->NextRoads = { R3m }; R6x->NextRoads = { R6m };
	R1x->NextRoads = { R1m }; R4x->NextRoads = { R4m }; R5x->NextRoads = { R5m };

	for (ASplineRoad* Road : B.AllRoads)
	{
		Road->FinishSpawning(Road->GetActorTransform());
	}

	// ================= Superficie =================
	for (const FPath* C : { &C1, &C2 })
	{
		B.Strip(*C, -PlatHalf, PlatHalf, MatAsphalt, ZAsphalt);
	}
	const FPath TopBox = Loop.Sub(STopMid - TBox - 1.0, STopMid + TBox + 1.0);
	B.Strip(TopBox, -PlatHalf, PlatHalf, MatAsphalt, ZAsphalt);
	B.Strip(Line(G + FV2(0, LegR), T - FV2(0, PlatHalf - 0.1)), -PlatHalf, PlatHalf, MatAsphalt, ZAsphalt);

	// Esquinas del cruce: bordillo de R = 10 m entre la secundaria y la principal.
	const FV2 CE = T + FV2(PlatHalf + CurbR, -(PlatHalf + CurbR)), CW = T + FV2(-(PlatHalf + CurbR), -(PlatHalf + CurbR));
	B.Fan(T + FV2(PlatHalf, -PlatHalf), Arc(CE, CurbR, 180.0, 90.0, 0.5), false, MatAsphalt, ZAsphalt);
	B.Fan(T + FV2(-PlatHalf, -PlatHalf), Arc(CW, CurbR, 0.0, 90.0, 0.5), false, MatAsphalt, ZAsphalt);

	// Glorieta: calzada anular, conectores, isleta central y separadoras.
	{
		FTrafficRoadStrip S;
		for (int32 k = 0; k <= 144; ++k)
		{
			S.Left.Add(U(G + Polar(RIn, 2.5 * k), ZAsphalt));
			S.Right.Add(U(G + Polar(ROut, 2.5 * k), ZAsphalt));
		}
		S.Material = MatAsphalt;
		B.Surface->Strips.Add(MoveTemp(S));
	}
	for (const FLeg* L : { &LegW, &LegE, &LegN })
	{
		B.Strip(L->Entry, -(HalfLane + 0.6), HalfLane + 0.6, MatAsphalt, ZAsphalt);
		B.Strip(L->Exit, -(HalfLane + 0.6), HalfLane + 0.6, MatAsphalt, ZAsphalt);
		// Prolongacion de la plataforma del ramal hasta la glorieta (bajo los conectores).
		const FV2 Uo = Polar(1.0, L->Phi);
		B.Strip(Line(G + Uo * (LegR + 1.0), G + Uo * (ROut - 1.0)), -PlatHalf, PlatHalf, MatAsphalt, ZAsphalt);
	}
	const FPath IslandRing = Arc(G, RIn, 0.0, 360.0, 0.5);
	B.Wall(IslandRing, ZAsphalt, ZIsland, MatCurb);
	B.Fan(G, IslandRing, true, MatGrass, ZIsland);

	for (const FLeg* L : { &LegW, &LegE, &LegN })
	{
		// Isleta separadora: entre los bordes interiores de entrada y salida, de r = 40 a r = 23.
		const FPath EIn = L->Entry.Offset(-(HalfLane + 0.6));
		const FPath XIn = L->Exit.Offset(-(HalfLane + 0.6));
		FPath Poly;
		for (const FV2& p : EIn.P) { const double r = FV2::Distance(p, G); if (r <= 40.0 && r >= 23.0) Poly.P.Add(p); }
		TArray<FV2> XPart;
		for (const FV2& p : XIn.P) { const double r = FV2::Distance(p, G); if (r <= 40.0 && r >= 23.0) XPart.Add(p); }
		Poly.P.Append(XPart);
		Poly.Finalize();
		if (Poly.P.Num() >= 3)
		{
			FV2 Cen(0, 0);
			for (const FV2& p : Poly.P) Cen += p;
			Cen /= Poly.P.Num();
			FPath Closed = Poly;
			Closed.P.Add(Poly.P[0]);
			Closed.Finalize();
			B.Wall(Closed, ZAsphalt, ZIsland, MatCurb);
			B.Fan(Cen, Poly, true, MatCurb, ZIsland);
		}
	}

	// ================= Marcas viales (8.2-IC) =================
	const double EdgeOff = CalzadaHalf - LineW * 0.5;   // borde M-2.6 dentro de la calzada
	const double M13Dash = 2.0, M13Gap = 5.5;            // M-1.3 (VM <= 60)

	// Bordes.
	B.LineMark(C1, 0.0, C1.Len(), EdgeOff, LineW);
	B.LineMark(C1, 0.0, C1.Len() - (CurbR + PlatHalf - TBox), -EdgeOff, LineW);
	B.LineMark(C2, 0.0, C2.Len(), EdgeOff, LineW);
	B.LineMark(C2, CurbR + PlatHalf - TBox, C2.Len(), -EdgeOff, LineW);
	B.LineMark(TopBox, 0.0, TopBox.Len(), EdgeOff, LineW);
	const double C3EdgeEnd = C3.Len() - (CurbR + PlatHalf - MinorApproachEnd);
	B.LineMark(C3, 0.0, C3EdgeEnd, EdgeOff, LineW);
	B.LineMark(C3, 0.0, C3EdgeEnd, -EdgeOff, LineW);
	// Bordes en las esquinas del cruce (concentricos con el bordillo).
	B.LineMark(Arc(CE, CurbR + 1.5, 180.0, 90.0, 0.5), 0.0, 1e9, 0.0, LineW);
	B.LineMark(Arc(CW, CurbR + 1.5, 0.0, 90.0, 0.5), 0.0, 1e9, 0.0, LineW);

	// Separacion de sentidos: discontinua M-1.3; continua M-2.2 antes de los nudos.
	B.LineMark(C1, 0.0, 30.0, 0.0, LineW);
	B.LineMark(C1, 30.0, C1.Len() - 50.0, 0.0, LineW, M13Dash, M13Gap);
	B.LineMark(C1, C1.Len() - 50.0, C1.Len() - 5.0, 0.0, LineW);
	B.LineMark(C1, C1.Len() - 5.0, C1.Len(), 0.0, LineW, M13Dash, M13Gap);
	B.LineMark(TopBox, 0.0, TopBox.Len(), 0.0, LineW, M13Dash, M13Gap);
	B.LineMark(C2, 0.0, 5.0, 0.0, LineW, M13Dash, M13Gap);
	B.LineMark(C2, 5.0, 50.0, 0.0, LineW);
	B.LineMark(C2, 50.0, C2.Len() - 30.0, 0.0, LineW, M13Dash, M13Gap);
	B.LineMark(C2, C2.Len() - 30.0, C2.Len(), 0.0, LineW);
	B.LineMark(C3, 0.0, 30.0, 0.0, LineW);
	B.LineMark(C3, 30.0, C3.Len() - 30.0, 0.0, LineW, M13Dash, M13Gap);
	const FPath C3Ext = Line(G + FV2(0, LegR), T - FV2(0, CalzadaHalf + 0.5));
	B.LineMark(C3Ext, C3.Len() - 30.0, C3Ext.Len(), 0.0, LineW);
	for (const FLeg* L : { &LegW, &LegE, &LegN })
	{
		const FV2 Uo = Polar(1.0, L->Phi);
		B.LineMark(Line(G + Uo * LegR, G + Uo * 40.0), 0.0, 1e9, 0.0, LineW);
		// Borde exterior de los conectores, hasta la calzada anular.
		const double SE = L->Entry.SAtRadius(G, ROut);
		B.LineMark(L->Entry, 0.0, SE > 0 ? SE : L->Entry.Len(), HalfLane - LineW * 0.5, LineW);
		const double SX = L->Exit.SAtRadius(G, ROut);
		B.LineMark(L->Exit, SX > 0 ? SX : 0.0, L->Exit.Len(), HalfLane - LineW * 0.5, LineW);
	}

	// Borde interior del anillo (continuo) y exterior (interrumpido en entradas y salidas).
	B.LineMark(Arc(G, RIn + LineW * 0.5 + 0.05, 0.0, 360.0, 0.5), 0.0, 1e9, 0.0, LineW);
	{
		const double R = ROut - LineW * 0.5;
		TArray<double> GapDeg;
		for (const FLeg* L : { &LegW, &LegE, &LegN })
		{
			for (const FPath* P : { &L->Entry, &L->Exit })
			{
				const double S = P->SAtRadius(G, R);
				if (S >= 0.0)
				{
					const FV2 Pc = P->At(S) - G;
					GapDeg.Add(FMath::RadiansToDegrees(FMath::Atan2(Pc.Y, Pc.X)));
				}
			}
		}
		const double HalfGap = FMath::RadiansToDegrees((HalfLane + 1.0) / R);
		auto InGap = [&](double Deg)
		{
			for (double Gd : GapDeg)
			{
				if (FMath::Abs(FMath::FindDeltaAngleDegrees(Deg, Gd)) < HalfGap) return true;
			}
			return false;
		};
		double Start = -1.0;
		for (double Deg = 0.0; Deg <= 360.0; Deg += 0.5)
		{
			const bool bGap = InGap(Deg) || Deg >= 360.0;
			if (!bGap && Start < 0.0) Start = Deg;
			if (bGap && Start >= 0.0)
			{
				B.LineMark(Arc(G, R, Start, Deg, 0.5), 0.0, 1e9, 0.0, LineW);
				Start = -1.0;
			}
		}
	}

	// Ceda el paso: lineas M-4.2 y triangulos M-6.5.
	for (const FLeg* L : { &LegW, &LegE, &LegN })
	{
		const double S = L->Entry.SAtRadius(G, YieldR);
		if (S < 0.0) continue;
		const FV2 C = L->Entry.At(S), D = L->Entry.Dir(S);
		const FV2 n = RightOf(D);
		B.YieldLine(C - n * (HalfLane - 0.1), C + n * (HalfLane - 0.1));
		B.YieldTriangle(L->Entry.At(FMath::Max(0.0, S - 3.0)), L->Entry.Dir(FMath::Max(0.0, S - 3.0)));
	}
	{
		const double YLine = Ly - CalzadaHalf - 0.2; // en el borde de la calzada principal
		B.YieldLine(FV2(0.1, YLine), FV2(CalzadaHalf - 0.1, YLine));
		B.YieldTriangle(FV2(HalfLane, YLine - 3.0), FV2(0, 1));
	}

	// ================= Senalizacion vertical (8.1-IC) =================
	const double Tri = 0.675, Circ = 0.45; // semianchos de placa (m)
	auto SAtLine = [&](const FPath& Full, const FPath& Entry)
	{
		const double S = Entry.SAtRadius(G, YieldR);
		return Full.Len() - Entry.Len() + (S >= 0.0 ? S : Entry.Len());
	};
	// Glorieta: P-4 a 150 m y R-1 sobre R-402 en la entrada.
	for (const TPair<const FPath*, const FPath*>& A : { TPair<const FPath*, const FPath*>(&D3, &LegW.Entry), TPair<const FPath*, const FPath*>(&D2, &LegE.Entry), TPair<const FPath*, const FPath*>(&D6, &LegN.Entry) })
	{
		const double SL = SAtLine(*A.Key, *A.Value);
		B.SignAlong(*A.Key, SL - 150.0, { TEXT("P-4") }, Tri);
		B.SignAlong(*A.Key, SL - 2.0, { TEXT("R-1"), TEXT("R-402") }, Tri);
	}
	// Cruce en T: P-1a / P-1b a 150 m en la principal; R-1 en la esquina de la secundaria.
	B.SignAlong(D4, D4.Len() - 150.0, { TEXT("P-1a") }, Tri);  // la secundaria queda a la derecha
	B.SignAlong(D1, D1.Len() - 150.0, { TEXT("P-1b") }, Tri);  // la secundaria queda a la izquierda
	B.Sign(T + FV2(PlatHalf + CurbR - (CurbR - 1.5) * 0.7071, -(PlatHalf + CurbR) + (CurbR - 1.5) * 0.7071), FV2(0, 1), { TEXT("R-1") });
	// Velocidad maxima 50 a la salida de cada nudo.
	B.SignAlong(D1, LegE.Exit.Len() + 40.0, { TEXT("R-301_50") }, Circ);
	B.SignAlong(D4, LegW.Exit.Len() + 40.0, { TEXT("R-301_50") }, Circ);
	B.SignAlong(D5, LegN.Exit.Len() + 40.0, { TEXT("R-301_50") }, Circ);
	B.SignAlong(D2, 40.0, { TEXT("R-301_50") }, Circ);
	B.SignAlong(D3, 40.0, { TEXT("R-301_50") }, Circ);
	B.SignAlong(D6, 40.0, { TEXT("R-301_50") }, Circ);

	B.Surface->Rebuild();

	// Coches y punto de vista (junto al cruce en T, mirando a la secundaria).
	World->SpawnActor<ATrafficCircuitPopulator>(FVector::ZeroVector, FRotator::ZeroRotator, SP)->SetActorLabel(TEXT("Trafico"));
	const FV2 ViewPos = T + FV2(28.0, -40.0);
	const FV2 Look = (T - ViewPos).GetSafeNormal();
	const FVector LookU(Look.X, -Look.Y, 0.0);
	World->SpawnActor<APlayerStart>(U(ViewPos, 900.f), FRotator(-15.f, FMath::RadiansToDegrees(FMath::Atan2(LookU.Y, LookU.X)), 0.f), SP);

	const FString Filename = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
	const bool bSaved = SavePackageTo(Package, World, PackageName, FPackageName::GetMapPackageExtension());
	UE_LOG(LogTrafficCircuit, Display, TEXT("CircuitoES %s: %s (%d carriles, %d senales, %d franjas)"),
		bSaved ? TEXT("guardado") : TEXT("ERROR al guardar"), *Filename, B.AllRoads.Num(), B.SignCount, B.Surface->Strips.Num());
	World->DestroyWorld(false);
	return bSaved ? 0 : 1;
#endif
}
