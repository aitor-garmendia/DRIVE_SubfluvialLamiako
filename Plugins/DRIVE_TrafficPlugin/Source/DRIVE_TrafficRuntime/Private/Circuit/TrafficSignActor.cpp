#include "Circuit/TrafficSignActor.h"

#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"

namespace
{
	struct FMeshBuf
	{
		TArray<FVector> V;
		TArray<int32> I;
		TArray<FVector> N;
		TArray<FVector2D> UV;

		int32 Add(const FVector& P, const FVector& Normal, const FVector2D& T = FVector2D::ZeroVector)
		{
			N.Add(Normal);
			UV.Add(T);
			return V.Add(P);
		}

		void Quad(const FVector& A, const FVector& B, const FVector& C, const FVector& D, const FVector& Normal)
		{
			const int32 a = Add(A, Normal), b = Add(B, Normal), c = Add(C, Normal), d = Add(D, Normal);
			I.Append({ a, b, c, a, c, d });
		}

		void Box(const FVector& Min, const FVector& Max)
		{
			const FVector P[8] = {
				{Min.X, Min.Y, Min.Z}, {Max.X, Min.Y, Min.Z}, {Max.X, Max.Y, Min.Z}, {Min.X, Max.Y, Min.Z},
				{Min.X, Min.Y, Max.Z}, {Max.X, Min.Y, Max.Z}, {Max.X, Max.Y, Max.Z}, {Min.X, Max.Y, Max.Z} };
			Quad(P[1], P[2], P[6], P[5], FVector::ForwardVector);
			Quad(P[3], P[0], P[4], P[7], -FVector::ForwardVector);
			Quad(P[2], P[3], P[7], P[6], FVector::RightVector);
			Quad(P[0], P[1], P[5], P[4], -FVector::RightVector);
			Quad(P[4], P[5], P[6], P[7], FVector::UpVector);
		}
	};
}

ATrafficSignActor::ATrafficSignActor()
{
	PrimaryActorTick.bCanEverTick = false;

	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void ATrafficSignActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Rebuild();
}

void ATrafficSignActor::BeginPlay()
{
	Super::BeginPlay();
	if (Mesh && Mesh->GetNumSections() == 0)
	{
		Rebuild();
	}
}

void ATrafficSignActor::Rebuild()
{
	if (!Mesh)
	{
		return;
	}
	Mesh->ClearAllMeshSections();

	// Placa: cara en X = FaceX (mirando a +X), chapa de 2 mm y reborde de 25 mm hacia atras.
	const float PostHalfDepth = PostSectionCm.Y * 0.5f;
	const float RimDepth = 2.5f;
	const float FaceX = PostHalfDepth + RimDepth + 0.2f;

	FMeshBuf Galv;
	int32 Section = 0;

	// Alturas: de abajo arriba, la ultima placa del array es la mas baja.
	float Z = BottomHeightCm;
	TArray<float> PlateBottom;
	PlateBottom.SetNum(Plates.Num());
	for (int32 p = Plates.Num() - 1; p >= 0; --p)
	{
		PlateBottom[p] = Z;
		Z += Plates[p].LaminaMm.Y * Plates[p].Scale / 10.f + PlateGapCm;
	}
	const float TopZ = Plates.Num() > 0 ? Z - PlateGapCm : BottomHeightCm;

	for (int32 p = 0; p < Plates.Num(); ++p)
	{
		const FTrafficSignPlate& Pl = Plates[p];
		if (Pl.OutlineMm.Num() < 3 || Pl.LaminaMm.X <= 0.f || Pl.LaminaMm.Y <= 0.f)
		{
			continue;
		}
		const float K = Pl.Scale / 10.f; // mm -> cm
		const float W = Pl.LaminaMm.X, H = Pl.LaminaMm.Y;
		const float ZCenter = PlateBottom[p] + H * K * 0.5f;

		// Visto de frente (desde +X), la derecha del observador es -Y.
		auto ToLocal = [&](const FVector2D& Q, float X)
		{
			return FVector(X, -(Q.X - W * 0.5f) * K, ZCenter - (Q.Y - H * 0.5f) * K);
		};

		FVector2D Centroid(0, 0);
		for (const FVector2D& Q : Pl.OutlineMm)
		{
			Centroid += Q;
		}
		Centroid /= Pl.OutlineMm.Num();

		// Cara (abanico desde el centroide: las placas de este catalogo son convexas).
		FMeshBuf Face;
		const int32 C = Face.Add(ToLocal(Centroid, FaceX), FVector::ForwardVector, FVector2D(Centroid.X / W, Centroid.Y / H));
		for (const FVector2D& Q : Pl.OutlineMm)
		{
			Face.Add(ToLocal(Q, FaceX), FVector::ForwardVector, FVector2D(Q.X / W, Q.Y / H));
		}
		const int32 N = Pl.OutlineMm.Num();
		for (int32 k = 0; k < N; ++k)
		{
			Face.I.Append({ C, 1 + k, 1 + (k + 1) % N });
		}
		Mesh->CreateMeshSection(Section, Face.V, Face.I, Face.N, Face.UV, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
		if (Pl.FaceMaterial)
		{
			Mesh->SetMaterial(Section, Pl.FaceMaterial);
		}
		++Section;

		// Dorso de chapa y reborde perimetral (galvanizado).
		const float BackX = FaceX - 0.2f;
		const int32 Cb = Galv.Add(ToLocal(Centroid, BackX), -FVector::ForwardVector);
		const int32 Base = Galv.V.Num();
		for (const FVector2D& Q : Pl.OutlineMm)
		{
			Galv.Add(ToLocal(Q, BackX), -FVector::ForwardVector);
		}
		for (int32 k = 0; k < N; ++k)
		{
			Galv.I.Append({ Cb, Base + (k + 1) % N, Base + k });
		}
		for (int32 k = 0; k < N; ++k)
		{
			const FVector2D& Q0 = Pl.OutlineMm[k];
			const FVector2D& Q1 = Pl.OutlineMm[(k + 1) % N];
			const FVector A = ToLocal(Q0, FaceX), B = ToLocal(Q1, FaceX);
			const FVector A2 = ToLocal(Q0, FaceX - RimDepth - 0.2f), B2 = ToLocal(Q1, FaceX - RimDepth - 0.2f);
			const FVector Out = FVector::CrossProduct(B - A, FVector::ForwardVector).GetSafeNormal();
			Galv.Quad(A, B, B2, A2, Out);
		}
	}

	// Poste: del suelo (enterrado 20 cm) al borde superior de la placa mas alta.
	Galv.Box(FVector(-PostHalfDepth, -PostSectionCm.X * 0.5f, -20.f), FVector(PostHalfDepth, PostSectionCm.X * 0.5f, TopZ - 2.f));

	Mesh->CreateMeshSection(Section, Galv.V, Galv.I, Galv.N, Galv.UV, TArray<FColor>(), TArray<FProcMeshTangent>(), false);
	if (GalvanizedMaterial)
	{
		Mesh->SetMaterial(Section, GalvanizedMaterial);
	}
}
