#include "Circuit/TrafficRoadSurfaceActor.h"

#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"

ATrafficRoadSurfaceActor::ATrafficRoadSurfaceActor()
{
	PrimaryActorTick.bCanEverTick = false;

	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Mesh"));
	RootComponent = Mesh;
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->bUseAsyncCooking = true;
}

void ATrafficRoadSurfaceActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	Rebuild();
}

void ATrafficRoadSurfaceActor::BeginPlay()
{
	Super::BeginPlay();
	if (Mesh && Mesh->GetNumSections() == 0)
	{
		Rebuild();
	}
}

void ATrafficRoadSurfaceActor::Rebuild()
{
	if (Mesh && bDrivableCollision)
	{
		Mesh->bUseComplexAsSimpleCollision = true;
		Mesh->bUseAsyncCooking = false;
		Mesh->SetCollisionProfileName(TEXT("BlockAll"));
		Mesh->SetCollisionObjectType(ECC_WorldStatic);
		Mesh->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	}
	if (!Mesh)
	{
		return;
	}
	Mesh->ClearAllMeshSections();

	const int32 NumMats = FMath::Max(1, Materials.Num());
	TArray<TArray<FVector>> V; V.SetNum(NumMats);
	TArray<TArray<int32>> I; I.SetNum(NumMats);
	TArray<TArray<FVector2D>> UV; UV.SetNum(NumMats);

	const FTransform& ToLocal = GetActorTransform();
	const float Tile = FMath::Max(1.f, UVTileCm);

	auto AddVert = [&](int32 M, const FVector& World)
	{
		const FVector L = ToLocal.InverseTransformPosition(World);
		UV[M].Add(FVector2D(World.X / Tile, World.Y / Tile));
		return V[M].Add(L);
	};

	for (const FTrafficRoadStrip& S : Strips)
	{
		const int32 N = FMath::Min(S.Left.Num(), S.Right.Num());
		if (N < 2)
		{
			continue;
		}
		const int32 M = FMath::Clamp(S.Material, 0, NumMats - 1);
		const int32 Base = V[M].Num();
		for (int32 k = 0; k < N; ++k)
		{
			AddVert(M, S.Left[k]);
			AddVert(M, S.Right[k]);
		}
		for (int32 k = 0; k + 1 < N; ++k)
		{
			const int32 a = Base + 2 * k, b = a + 1, c = a + 2, d = a + 3;
			I[M].Append({ a, c, b, b, c, d });
		}
	}

	for (const FTrafficRoadFan& F : Fans)
	{
		const int32 N = F.Ring.Num();
		if (N < 2)
		{
			continue;
		}
		const int32 M = FMath::Clamp(F.Material, 0, NumMats - 1);
		const int32 C = AddVert(M, F.Center);
		const int32 Base = V[M].Num();
		for (const FVector& P : F.Ring)
		{
			AddVert(M, P);
		}
		const int32 Last = F.bClosed ? N : N - 1;
		for (int32 k = 0; k < Last; ++k)
		{
			I[M].Append({ C, Base + k, Base + (k + 1) % N });
		}
	}

	for (int32 M = 0; M < NumMats; ++M)
	{
		if (I[M].Num() == 0)
		{
			continue;
		}
		// Orientar cada triangulo hacia arriba (cara visible = +Z con el convenio de UE): asi no
		// depende del sentido en que vengan las polilineas. Los verticales (bordillos) se dejan.
		for (int32 t = 0; t + 2 < I[M].Num(); t += 3)
		{
			const FVector& A = V[M][I[M][t]];
			const FVector& B = V[M][I[M][t + 1]];
			const FVector& C = V[M][I[M][t + 2]];
			const float Nz = FVector::CrossProduct(C - A, B - A).Z;
			if (Nz < 0.f)
			{
				Swap(I[M][t + 1], I[M][t + 2]);
			}
		}
		TArray<FVector> Normals;
		Normals.Init(FVector::UpVector, V[M].Num());
		Mesh->CreateMeshSection(M, V[M], I[M], Normals, UV[M], TArray<FColor>(), TArray<FProcMeshTangent>(),
			bDrivableCollision && (M == 0 || M == 3));
		if (Materials.IsValidIndex(M) && Materials[M])
		{
			Mesh->SetMaterial(M, Materials[M]);
		}
	}
}
