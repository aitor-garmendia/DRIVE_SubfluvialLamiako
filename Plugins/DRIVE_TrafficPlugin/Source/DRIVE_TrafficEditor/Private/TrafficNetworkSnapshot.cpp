#include "TrafficNetworkSnapshot.h"
#include "Objects/SplineRoad.h"
#include "Components/TrafficIntersectionController.h"
#include "Components/TrafficRoundaboutController.h"
#include "Dom/JsonObject.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"

namespace
{
	/** Sin registrar (mapa leido sin abrir) la transformacion de mundo no esta calculada: se usa la relativa de la raiz. */
	FTransform RoadTransform(const ASplineRoad& Road)
	{
		const USplineComponent& S = *Road.Spline;
		return S.IsRegistered() ? S.GetComponentTransform()
			: FTransform(S.GetRelativeRotation(), S.GetRelativeLocation(), S.GetRelativeScale3D());
	}

	FString SidecarPath()
	{
		return FPaths::ProjectDir() / TEXT("Claude/trafico_landxml/ediciones_carriles.json");
	}
}

bool FTrafficNetworkSnapshot::ReadWorld(UWorld* World)
{
	*this = FTrafficNetworkSnapshot();
	if (!World)
	{
		return false;
	}
	TArray<ASplineRoad*> Roads;
	for (TActorIterator<ASplineRoad> It(World); It; ++It)
	{
		Roads.Add(*It);
	}
	Source = World->GetMapName();
	Package = World->GetOutermost()->GetName();
	SourceWorld = World;
	Build(Roads);
	return Lanes.Num() > 0;
}

bool FTrafficNetworkSnapshot::ReadPackage(const FString& MapPackage)
{
	*this = FTrafficNetworkSnapshot();
	if (!FPackageName::DoesPackageExist(MapPackage))
	{
		return false;
	}
	UPackage* Loaded = LoadPackage(nullptr, *MapPackage, LOAD_None);
	UWorld* World = Loaded ? UWorld::FindWorldInPackage(Loaded) : nullptr;
	if (!World || !World->PersistentLevel)
	{
		return false;
	}
	Package = MapPackage;
	TArray<ASplineRoad*> Roads;
	for (AActor* A : World->PersistentLevel->Actors)
	{
		if (ASplineRoad* R = Cast<ASplineRoad>(A))
		{
			Roads.Add(R);
		}
	}
	Source = FPackageName::GetShortName(MapPackage);
	Held.Reset(World);
	SourceWorld = World;
	Build(Roads);
	return Lanes.Num() > 0;
}

void FTrafficNetworkSnapshot::Build(const TArray<ASplineRoad*>& Roads)
{
	TMap<const ASplineRoad*, int32> Index;
	for (ASplineRoad* R : Roads)
	{
		if (IsValid(R) && R->Spline && R->Spline->GetNumberOfSplinePoints() > 1)
		{
			Index.Add(R, Index.Num());
		}
	}
	Lanes.SetNum(Index.Num());
	const auto Find = [&Index](const ASplineRoad* R) { const int32* I = R ? Index.Find(R) : nullptr; return I ? *I : INDEX_NONE; };
	for (const TPair<const ASplineRoad*, int32>& Pair : Index)
	{
		const ASplineRoad& R = *Pair.Key;
		FTrafficLaneInfo& L = Lanes[Pair.Value];
		L.Name = R.GetActorLabel();
		L.Actor = const_cast<ASplineRoad*>(&R);
		const FTransform T = RoadTransform(R);
		L.bClosed = R.Spline->IsClosedLoop();
		for (int32 i = 0; i < R.Spline->GetNumberOfSplinePoints(); ++i)
		{
			L.Control.Add(T.TransformPosition(R.Spline->GetLocationAtSplinePoint(i, ESplineCoordinateSpace::Local)));
		}
		Resample(L);
		L.LimitKmh = R.LaneSpeedLimitKmh;
		L.bOpenEnd = R.bOpenEnd;
		L.bNoPhysics = R.bNoPhysicsTraffic;
		L.Kind = R.bIsRoundaboutRing ? ETrafficLaneKind::RoundaboutRing
			: (R.bIsRoundaboutApproach || R.bIsRoundaboutExit) ? ETrafficLaneKind::RoundaboutLink
			: R.bIsForcedMergeLane ? ETrafficLaneKind::Merge
			: (R.bIsIntersectionApproach || R.bIsIntersectionExit) ? ETrafficLaneKind::Approach
			: R.bOpenEnd ? ETrafficLaneKind::OpenEnd : ETrafficLaneKind::Normal;
		for (const ASplineRoad* Nx : R.NextRoads)
		{
			const int32 I = Find(Nx);
			if (I != INDEX_NONE)
			{
				L.Next.AddUnique(I);
			}
			else
			{
				L.bEmptyLink = true;
			}
		}
		L.Left = Find(R.LeftParallel);
		L.Right = Find(R.RightParallel);
		L.MergeTarget = Find(R.MergeTargetLane);
		L.bIntersectionEntry = R.bIsIntersectionApproach;
		L.bIntersectionExit = R.bIsIntersectionExit;
		if (L.bIntersectionEntry || L.bIntersectionExit) { L.Junction = R.IntersectionController; }
		const ASplineRoad* Ring = R.RoundaboutController ? R.RoundaboutController->RingLane : nullptr;
		L.RingIn = R.bIsRoundaboutApproach ? Find(Ring) : INDEX_NONE;
		L.RingOut = R.bIsRoundaboutExit ? Find(Ring) : INDEX_NONE;
		if (R.bIsRoundaboutRing && R.RoundaboutController && R.RoundaboutController->OuterRing)
		{
			L.OuterRing = Find(R.RoundaboutController->OuterRing->RingLane);
		}
		switch (R.ApproachRule)
		{
		case ETrafficApproachRule::Priority: L.Rule = TEXT("prioridad"); break;
		case ETrafficApproachRule::Yield: L.Rule = TEXT("ceda el paso"); break;
		case ETrafficApproachRule::Stop: L.Rule = TEXT("stop"); break;
		default: break;
		}
	}
	Recheck();
}

void FTrafficNetworkSnapshot::Recheck()
{
	NumLinks = 0;
	NumLanes = 0;
	NumFaulty = 0;
	for (FTrafficLaneInfo& L : Lanes)
	{
		L.Prev.Reset();
		L.Faults.Reset();
		NumLanes += L.bDeleted ? 0 : 1;
		L.Next.RemoveAll([this](int32 N) { return !Lanes.IsValidIndex(N) || Lanes[N].bDeleted; });
		// El gris es solo para donde de verdad acaba la red.
		if (L.Kind == ETrafficLaneKind::OpenEnd && (L.Next.Num() || !L.bOpenEnd)) { L.Kind = ETrafficLaneKind::Normal; }
		else if (L.Kind == ETrafficLaneKind::Normal && L.bOpenEnd && L.Next.IsEmpty()) { L.Kind = ETrafficLaneKind::OpenEnd; }
	}
	for (int32 i = 0; i < Lanes.Num(); ++i)
	{
		if (Lanes[i].bDeleted)
		{
			continue;
		}
		for (const int32 N : Lanes[i].Next)
		{
			Lanes[N].Prev.AddUnique(i);
			++NumLinks;
		}
	}
	FindFaults();
}

int32 FTrafficNetworkSnapshot::NumJunctionEntries(const ATrafficIntersectionController* Junction) const
{
	int32 N = 0;
	for (const FTrafficLaneInfo& L : Lanes)
	{
		N += !L.bDeleted && L.bIntersectionEntry && L.Next.Num() && Junction && L.Junction.Get() == Junction ? 1 : 0;
	}
	return N;
}

void FTrafficNetworkSnapshot::LeaveJunction(int32 Lane)
{
	FTrafficLaneInfo& L = Lanes[Lane];
	L.Junction.Reset();
	L.bIntersectionEntry = L.bIntersectionExit = false;
	L.Rule.Reset();
	L.bJunctionEdited = true;
	if (L.Kind == ETrafficLaneKind::Approach) { L.Kind = ETrafficLaneKind::Normal; }
}

void FTrafficNetworkSnapshot::FindFaults()
{
	for (int32 i = 0; i < Lanes.Num(); ++i)
	{
		FTrafficLaneInfo& L = Lanes[i];
		if (L.bDeleted || L.Points.Num() < 2)
		{
			continue;
		}
		if (L.bEmptyLink)
		{
			L.Faults.Add(TEXT("tiene una conexión vacía"));
		}
		if (L.Kind == ETrafficLaneKind::Merge && L.MergeTarget == INDEX_NONE)
		{
			L.Faults.Add(TEXT("se incorpora, pero no dice a qué carril"));
		}
		if (L.Next.IsEmpty() && !L.bOpenEnd && L.Kind != ETrafficLaneKind::Merge && L.Kind != ETrafficLaneKind::RoundaboutRing && !L.bClosed)
		{
			L.Faults.Add(TEXT("acaba sin salida"));
		}
		if (L.LengthCm < 300.f)
		{
			L.Faults.Add(FString::Printf(TEXT("mide solo %.1f m"), L.LengthCm / 100.f));
		}
		for (const int32 N : L.Next)
		{
			const FTrafficLaneInfo& Nx = Lanes[N];
			// En las glorietas se entra y se sale a mitad del anillo: ahi no tienen que coincidir los extremos.
			if (L.Kind == ETrafficLaneKind::RoundaboutRing || Nx.Kind == ETrafficLaneKind::RoundaboutRing || Nx.Points.Num() < 2)
			{
				continue;
			}
			const float Gap = FVector::Dist(L.Points.Last(), Nx.Points[0]);
			// En un cruce gestionado el coche cruza la caja por su cuenta: hay hueco a proposito.
			const float MaxGap = L.Kind == ETrafficLaneKind::Approach ? 6000.f : 100.f;
			if (Gap > MaxGap)
			{
				L.Faults.Add(FString::Printf(TEXT("salto de %.1f m hasta %s"), Gap / 100.f, *Nx.Name));
			}
			else if (L.Kind != ETrafficLaneKind::Approach)
			{
				const FVector A = (L.Points.Last() - L.Points[L.Points.Num() - 2]).GetSafeNormal();
				const FVector B = (Nx.Points[1] - Nx.Points[0]).GetSafeNormal();
				const float Deg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct(A, B), -1.0, 1.0)));
				if (Deg > 30.f)
				{
					L.Faults.Add(FString::Printf(TEXT("quiebro de %.0f grados hacia %s"), Deg, *Nx.Name));
				}
			}
		}
		const auto CheckSide = [this, i, &L](int32 Side, bool bLeft)
		{
			// El destino de una incorporacion no es un vecino de ida y vuelta.
			if (!Lanes.IsValidIndex(Side) || Lanes[Side].bDeleted || Side == L.MergeTarget)
			{
				return;
			}
			const FTrafficLaneInfo& S = Lanes[Side];
			if ((bLeft ? S.Right : S.Left) != i)
			{
				L.Faults.Add(FString::Printf(TEXT("%s es su vecino, pero no al revés"), *S.Name));
			}
			float Best = BIG_NUMBER;
			const FVector M = L.Mid();
			for (const FVector& P : S.Points)
			{
				Best = FMath::Min(Best, (float)FVector::Dist2D(P, M));
			}
			if (Best > 900.f)
			{
				L.Faults.Add(FString::Printf(TEXT("su vecino %s queda a %.0f m"), *S.Name, Best / 100.f));
			}
		};
		CheckSide(L.Left, true);
		CheckSide(L.Right, false);
		NumFaulty += L.Faults.Num() > 0 ? 1 : 0;
	}
}

void FTrafficNetworkSnapshot::Resample(FTrafficLaneInfo& L)
{
	// La misma curva que hara la spline: puntos con tangentes automaticas.
	FInterpCurveVector Curve;
	for (int32 i = 0; i < L.Control.Num(); ++i)
	{
		Curve.Points.Emplace((float)i, L.Control[i], FVector::ZeroVector, FVector::ZeroVector, CIM_CurveAuto);
	}
	if (L.bClosed)
	{
		Curve.SetLoopKey((float)L.Control.Num());
	}
	Curve.AutoSetTangents(0.f, false);
	L.Points.Reset();
	L.LengthCm = 0.f;
	if (L.Control.Num() < 2)
	{
		return;
	}
	const int32 Segments = L.bClosed ? L.Control.Num() : L.Control.Num() - 1;
	for (int32 i = 0; i < Segments; ++i)
	{
		const float Len = FVector::Dist(L.Control[i], L.Control[(i + 1) % L.Control.Num()]);
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(Len / 400.f), 1, 50);
		for (int32 k = 0; k < Steps; ++k)
		{
			L.Points.Add(Curve.Eval(i + (float)k / Steps, FVector::ZeroVector));
		}
	}
	L.Points.Add(L.bClosed ? L.Control[0] : L.Control.Last());
	for (int32 i = 1; i < L.Points.Num(); ++i)
	{
		L.LengthCm += FVector::Dist(L.Points[i - 1], L.Points[i]);
	}
}

int32 FTrafficNetworkSnapshot::AddLane(const TArray<FVector>& Control, float LimitKmh)
{
	TSet<FString> Names;
	for (const FTrafficLaneInfo& L : Lanes)
	{
		Names.Add(L.Name);
	}
	FTrafficLaneInfo New;
	int32 n = 1;
	do
	{
		New.Name = FString::Printf(TEXT("Nuevo_%03d"), n++);
	}
	while (Names.Contains(New.Name));
	New.Control = Control;
	New.LimitKmh = LimitKmh;
	New.MarkAll();
	Resample(New);
	return Lanes.Add(MoveTemp(New));
}

int32 FTrafficNetworkSnapshot::RampOwner(int32 Ramp) const
{
	const FTrafficLaneInfo& R = Lanes[Ramp];
	if (R.bDeleted || R.RingIn == INDEX_NONE || R.RingOut != INDEX_NONE || R.bClosed || R.MergeTarget != INDEX_NONE || R.Junction.IsValid() || R.LengthCm > 5000.f)
	{
		return INDEX_NONE;
	}
	int32 Owner = INDEX_NONE;
	for (int32 i = 0; i < Lanes.Num(); ++i)
	{
		if (!Lanes[i].bDeleted && i != Ramp && Lanes[i].Next.Contains(Ramp))
		{
			if (Owner != INDEX_NONE) { return INDEX_NONE; }
			Owner = i;
		}
	}
	if (Owner == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	const FTrafficLaneInfo& P = Lanes[Owner];
	return P.Next.Num() == 1 && !P.IsRing() && !P.bClosed && P.RingIn == INDEX_NONE && P.RingOut == INDEX_NONE && P.MergeTarget == INDEX_NONE
		&& !P.bIntersectionEntry && FVector::Dist(P.End(), R.Start()) < 100.f ? Owner : INDEX_NONE;
}

int32 FTrafficNetworkSnapshot::AbsorbRamp(int32 Ramp)
{
	const int32 Owner = RampOwner(Ramp);
	if (Owner == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	FTrafficLaneInfo& R = Lanes[Ramp];
	FTrafficLaneInfo& P = Lanes[Owner];
	for (int32 i = 1; i < R.Control.Num(); ++i) { P.Control.Add(R.Control[i]); }
	P.DropCurve();
	Resample(P);
	P.RingIn = R.RingIn;
	P.Next = { R.RingIn };
	P.Kind = ETrafficLaneKind::RoundaboutLink;
	P.bOpenEnd = false;
	P.bEdited = P.bLinksEdited = P.bPropsEdited = P.bRingEdited = true;
	R.bDeleted = true;
	for (FTrafficLaneInfo& L : Lanes)
	{
		if (!L.bDeleted && L.MergeTarget == Ramp) { L.MergeTarget = Owner; L.bMergeEdited = true; }
		if (!L.bDeleted && L.Left == Ramp) { L.Left = Owner; L.bSidesEdited = true; }
		if (!L.bDeleted && L.Right == Ramp) { L.Right = Owner; L.bSidesEdited = true; }
	}
	return Owner;
}

void FTrafficNetworkSnapshot::SplitGroup(int32 Lane, float S, TMap<int32, float>& Out) const
{
	constexpr float Margin = 1000.f;
	Out.Reset();
	TArray<int32> Queue = { Lane };
	FVector P, Dir;
	AtDistance(Lane, S, P, Dir);
	Out.Add(Lane, S);
	for (int32 q = 0; q < Queue.Num(); ++q)
	{
		const FTrafficLaneInfo& L = Lanes[Queue[q]];
		for (const int32 Side : { L.Left, L.Right })
		{
			if (!Lanes.IsValidIndex(Side) || Out.Contains(Side) || Side == L.MergeTarget)
			{
				continue;
			}
			const FTrafficLaneInfo& O = Lanes[Side];
			if (O.bDeleted || O.bClosed || O.IsRing() || O.bIntersectionEntry || O.Kind == ETrafficLaneKind::Merge)
			{
				continue;
			}
			float OS = 0.f;
			const FVector Q = NearestOnLane(Side, P, &OS);
			FVector OP, OD;
			AtDistance(Side, OS, OP, OD);
			if (OS > Margin && O.LengthCm - OS > Margin && FVector::Dist(P, Q) < 2500.f && FVector::DotProduct(Dir, OD) > 0.8)
			{
				Out.Add(Side, OS);
				Queue.Add(Side);
			}
		}
	}
}

TArray<int32> FTrafficNetworkSnapshot::SplitTouches(const TMap<int32, float>& Group) const
{
	TArray<int32> Out;
	for (int32 i = 0; i < Lanes.Num(); ++i)
	{
		const FTrafficLaneInfo& L = Lanes[i];
		if (Group.Contains(i) || (!L.bDeleted && (Group.Contains(L.MergeTarget) || Group.Contains(L.Left) || Group.Contains(L.Right)))) { Out.Add(i); }
	}
	return Out;
}

void FTrafficNetworkSnapshot::Split(const TMap<int32, float>& Group, TMap<int32, int32>& OutRest)
{
	OutRest.Reset();
	const int32 NumOld = Lanes.Num();
	// Quien apunta a cada carril de los que se cortan (antes de cortarlos): en que mitad cae.
	struct FRef { int32 Lane, To; bool bRest; };
	TArray<FRef> MergeRefs, LeftRefs, RightRefs;
	for (int32 i = 0; i < NumOld; ++i)
	{
		const FTrafficLaneInfo& L = Lanes[i];
		if (L.bDeleted) { continue; }
		const auto Ref = [&](int32 To, const FVector& P, TArray<FRef>& Refs)
		{
			if (const float* S = Group.Find(To))
			{
				float At = 0.f;
				NearestOnLane(To, P, &At);
				Refs.Add({ i, To, At > *S });
			}
		};
		Ref(L.MergeTarget, L.End(), MergeRefs);
		if (!Group.Contains(i))
		{
			Ref(L.Left, L.Mid(), LeftRefs);
			Ref(L.Right, L.Mid(), RightRefs);
		}
	}
	for (const TPair<int32, float>& G : Group)
	{
		const float S = G.Value;
		// Puntos de control a cada lado, mas el del corte y dos muy cerca: asi los dos tramos llegan con la misma direccion.
		TArray<FVector> First, Second;
		FVector P, Before, After, Dir;
		AtDistance(G.Key, S, P, Dir);
		AtDistance(G.Key, S - 250.f, Before, Dir);
		AtDistance(G.Key, S + 250.f, After, Dir);
		for (const FVector& C : Lanes[G.Key].Control)
		{
			float At = 0.f;
			NearestOnLane(G.Key, C, &At);
			if (At < S - 400.f) { First.Add(C); }
			else if (At > S + 400.f) { Second.Add(C); }
		}
		First.Append({ Before, P });
		Second.Insert(After, 0);
		Second.Insert(P, 0);
		const int32 New = AddLane(Second, Lanes[G.Key].LimitKmh);
		OutRest.Add(G.Key, New);
		FTrafficLaneInfo& A = Lanes[G.Key];
		FTrafficLaneInfo& B = Lanes[New];
		B.Next = A.Next;
		B.MergeTarget = A.MergeTarget;
		B.RingIn = A.RingIn;
		B.bOpenEnd = A.bOpenEnd;
		B.Left = A.Left;
		B.Right = A.Right;
		B.Kind = A.Kind == ETrafficLaneKind::Merge ? ETrafficLaneKind::Merge
			: A.RingIn != INDEX_NONE ? ETrafficLaneKind::RoundaboutLink : ETrafficLaneKind::Normal;
		if (A.Kind == ETrafficLaneKind::Merge || (A.Kind == ETrafficLaneKind::RoundaboutLink && A.RingOut == INDEX_NONE))
		{
			A.Kind = ETrafficLaneKind::Normal;
		}
		A.bMergeEdited |= A.MergeTarget != INDEX_NONE;
		A.bRingEdited |= A.RingIn != INDEX_NONE;
		A.MergeTarget = A.RingIn = INDEX_NONE;
		A.bOpenEnd = false;
		A.Next = { New };
		A.Control = First;
		A.DropCurve();
		Resample(A);
		A.bEdited = A.bLinksEdited = A.bPropsEdited = A.bSidesEdited = true;
	}
	for (const TPair<int32, int32>& R : OutRest)
	{
		FTrafficLaneInfo& B = Lanes[R.Value];
		if (const int32* X = OutRest.Find(B.Left)) { B.Left = *X; }
		if (const int32* X = OutRest.Find(B.Right)) { B.Right = *X; }
	}
	for (const FRef& F : MergeRefs)
	{
		if (!F.bRest) { continue; }
		// Si el que se incorpora tambien se ha cortado, la incorporacion la lleva su segunda mitad.
		const int32* Rest = OutRest.Find(F.Lane);
		FTrafficLaneInfo& L = Lanes[Rest ? *Rest : F.Lane];
		L.MergeTarget = OutRest[F.To];
		L.bMergeEdited = true;
		if (Group.Contains(L.Left) || L.Left == F.To) { L.Left = L.MergeTarget; }
	}
	for (const FRef& F : LeftRefs) { if (F.bRest && Lanes[F.Lane].Left == F.To) { Lanes[F.Lane].Left = OutRest[F.To]; Lanes[F.Lane].bSidesEdited = true; } }
	for (const FRef& F : RightRefs) { if (F.bRest && Lanes[F.Lane].Right == F.To) { Lanes[F.Lane].Right = OutRest[F.To]; Lanes[F.Lane].bSidesEdited = true; } }
}

FVector FTrafficNetworkSnapshot::NearestOnLane(int32 Lane, const FVector& P, float* OutS) const
{
	FVector Best = P;
	float BestD = BIG_NUMBER, S = 0.f, BestS = 0.f;
	if (Lanes.IsValidIndex(Lane))
	{
		const TArray<FVector>& Pts = Lanes[Lane].Points;
		for (int32 i = 1; i < Pts.Num(); ++i)
		{
			const FVector Q = FMath::ClosestPointOnSegment(P, Pts[i - 1], Pts[i]);
			const float D = FVector::DistSquared(Q, P);
			if (D < BestD)
			{
				BestD = D;
				Best = Q;
				BestS = S + FVector::Dist(Pts[i - 1], Q);
			}
			S += FVector::Dist(Pts[i - 1], Pts[i]);
		}
	}
	if (OutS) { *OutS = BestS; }
	return Best;
}

void FTrafficNetworkSnapshot::AtDistance(int32 Lane, float S, FVector& OutP, FVector& OutDir) const
{
	const FTrafficLaneInfo& L = Lanes[Lane];
	const TArray<FVector>& Pts = L.Points;
	if (Pts.Num() < 2)
	{
		OutP = L.Start();
		OutDir = FVector::ForwardVector;
		return;
	}
	if (L.bClosed && L.LengthCm > 1.f)
	{
		S = FMath::Fmod(S, L.LengthCm);
		if (S < 0.f) { S += L.LengthCm; }
	}
	for (int32 i = 1; i < Pts.Num(); ++i)
	{
		const float D = FVector::Dist(Pts[i - 1], Pts[i]);
		if (S <= D || i == Pts.Num() - 1)
		{
			OutP = FMath::Lerp(Pts[i - 1], Pts[i], FMath::Clamp(S / FMath::Max(1.f, D), 0.f, 1.f));
			OutDir = (Pts[i] - Pts[i - 1]).GetSafeNormal();
			return;
		}
		S -= D;
	}
}

bool FTrafficNetworkSnapshot::IsStale() const
{
	const UWorld* W = SourceWorld.Get();
	return !Lanes.IsEmpty() && (!W || W->WorldType == EWorldType::PIE);
}

bool FTrafficNetworkSnapshot::HasUnsaved() const
{
	return Lanes.ContainsByPredicate([](const FTrafficLaneInfo& L)
	{
		return L.bDeleted ? L.Actor.IsValid() : L.AnyEdit();
	});
}

ASplineRoad* FTrafficNetworkSnapshot::CreateActor(FTrafficLaneInfo& L)
{
	UWorld* World = SourceWorld.Get();
	if (!World || !World->PersistentLevel || L.Control.Num() < 2)
	{
		return nullptr;
	}
	ASplineRoad* Road = nullptr;
	if (Held)
	{
		// Mapa sin abrir: el actor se anade a mano a la lista del nivel; el motor lo registra al abrirlo.
		Road = NewObject<ASplineRoad>(World->PersistentLevel, NAME_None, RF_Transactional);
		World->PersistentLevel->Actors.Add(Road);
		// Un actor creado por la via normal trae su identificador; sin el, guardar el mapa hace caer el editor.
		if (const FStructProperty* Guid = FindFProperty<FStructProperty>(AActor::StaticClass(), TEXT("ActorGuid")))
		{
			*Guid->ContainerPtrToValuePtr<FGuid>(Road) = FGuid::NewGuid();
		}
	}
	else
	{
		Road = World->SpawnActor<ASplineRoad>();
	}
	if (Road && Road->Spline)
	{
		Road->SetActorLabel(L.Name, false);
		Road->Spline->SetRelativeLocation(L.Control[0]);
		Road->bOverrideSpeedLimit = true;
		Road->LaneSide = ETrafficLaneSide::RightMost;
	}
	return Road;
}

bool FTrafficNetworkSnapshot::Save(FString& OutError)
{
	OutError.Reset();
	UWorld* World = SourceWorld.Get();
	if (IsStale())
	{
		OutError = TEXT("La red se leyó durante una partida que ya terminó: no se puede guardar. Pulsa \"Volver a leer la red\" y repite los cambios.");
		return false;
	}
	if (!World || !HasUnsaved())
	{
		OutError = TEXT("No hay cambios que guardar.");
		return false;
	}
	UPackage* Pkg = World->GetOutermost();
	// Copia del mapa anterior, por si hay que volver atras.
	FString File;
	if (FPackageName::TryConvertLongPackageNameToFilename(Pkg->GetName(), File, FPackageName::GetMapPackageExtension()))
	{
		const FString Copy = FPaths::ProjectSavedDir() / TEXT("CopiasTrafico") / FString::Printf(TEXT("%s_%s.umap"),
			*FPackageName::GetShortName(Pkg), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
		if (IFileManager::Get().Copy(*Copy, *File) != COPY_OK)
		{
			OutError = TEXT("No se pudo hacer la copia del mapa: no se guarda nada.");
			return false;
		}
	}

	// 1) Altas y bajas
	for (FTrafficLaneInfo& L : Lanes)
	{
		if (!L.bDeleted && !L.Actor.IsValid())
		{
			L.Actor = CreateActor(L);
			if (!L.Actor.IsValid())
			{
				OutError = FString::Printf(TEXT("No se pudo crear el carril %s."), *L.Name);
				return false;
			}
			Created.Add(L.Name);
			Deleted.Remove(L.Name);
		}
	}
	for (FTrafficLaneInfo& L : Lanes)
	{
		ASplineRoad* Road = L.bDeleted ? L.Actor.Get() : nullptr;
		if (!Road)
		{
			continue;
		}
		for (const FTrafficLaneInfo& O : Lanes)
		{
			if (ASplineRoad* Other = O.Actor.Get(); Other && Other != Road)
			{
				if (ATrafficRoundaboutController* RB = Other->bIsRoundaboutRing ? Other->RoundaboutController : nullptr)
				{
					RB->Entries.RemoveAll([Road](const FRoundaboutEntry& X) { return X.ApproachLane == Road; });
					RB->Exits.RemoveAll([Road](const FRoundaboutExit& X) { return X.ExitLane == Road; });
				}
				if (ATrafficIntersectionController* IC = Other->IntersectionController)
				{
					IC->AllowedRoutes.RemoveAll([Road](const FIntersectionLaneRoute& X) { return X.EntryLane == Road || X.ExitLane == Road; });
					IC->EntryLanes.Remove(Road);
				}
				Other->NextRoads.Remove(Road);
				if (Other->LeftParallel == Road) { Other->LeftParallel = nullptr; }
				if (Other->RightParallel == Road) { Other->RightParallel = nullptr; }
				if (Other->MergeTargetLane == Road) { Other->MergeTargetLane = nullptr; }
			}
		}
		if (Held)
		{
			World->PersistentLevel->Actors.Remove(Road);
			Road->MarkAsGarbage();
		}
		else
		{
			World->EditorDestroyActor(Road, true);
		}
		L.Actor.Reset();
		Created.Remove(L.Name);
		Deleted.Add(L.Name);
	}

	// 2) Trayectorias, conexiones y datos
	for (FTrafficLaneInfo& L : Lanes)
	{
		ASplineRoad* Road = L.bDeleted ? nullptr : L.Actor.Get();
		if (!Road || !Road->Spline)
		{
			continue;
		}
		if (L.bEdited)
		{
			const FTransform T = RoadTransform(*Road);
			TArray<FVector> Local;
			for (const FVector& P : L.Control)
			{
				Local.Add(T.InverseTransformPosition(P));
			}
			Road->Spline->SetSplinePoints(Local, ESplineCoordinateSpace::Local, true);
			Road->Spline->bSplineHasBeenEdited = true;
			TouchedPts.Add(L.Name);
		}
		if (L.bJunctionEdited)
		{
			ATrafficIntersectionController* Old = Road->IntersectionController;
			ATrafficIntersectionController* IC = L.Junction.Get();
			if (Old && Old != IC)
			{
				Old->EntryLanes.Remove(Road);
				Old->ExitLanes.Remove(Road);
				Old->AllowedRoutes.RemoveAll([Road](const FIntersectionLaneRoute& X) { return X.EntryLane == Road || X.ExitLane == Road; });
			}
			Road->IntersectionController = IC;
			Road->bIsIntersectionApproach = IC && L.bIntersectionEntry;
			Road->bIsIntersectionExit = IC && L.bIntersectionExit;
			if (Road->bIsIntersectionApproach) { IC->EntryLanes.AddUnique(Road); }
			if (Road->bIsIntersectionExit) { IC->ExitLanes.AddUnique(Road); }
			if (!IC) { TouchedJunctions.Add(L.Name); }
			else { TouchedJunctions.Remove(L.Name); }
		}
		if (L.bLinksEdited)
		{
			Road->NextRoads.Reset();
			for (const int32 N : L.Next)
			{
				if (ASplineRoad* Nx = Lanes[N].Actor.Get())
				{
					Road->NextRoads.Add(Nx);
				}
			}
			Road->NextRoadWeights.Reset();
			TouchedLinks.Add(L.Name);
			// Cruce con control de paso: sus recorridos permitidos son los de las conexiones.
			if (L.bIntersectionEntry && Road->IntersectionController)
			{
				ATrafficIntersectionController* IC = Road->IntersectionController;
				IC->AllowedRoutes.RemoveAll([Road](const FIntersectionLaneRoute& X) { return X.EntryLane == Road && !Road->NextRoads.Contains(X.ExitLane); });
				for (ASplineRoad* Nx : Road->NextRoads)
				{
					if (!IC->AllowedRoutes.ContainsByPredicate([Road, Nx](const FIntersectionLaneRoute& X) { return X.EntryLane == Road && X.ExitLane == Nx; }))
					{
						FIntersectionLaneRoute New;
						New.EntryLane = Road;
						New.ExitLane = Nx;
						IC->AllowedRoutes.Add(New);
						Nx->bIsIntersectionExit = true;
						Nx->IntersectionController = IC;
					}
				}
				if (Road->NextRoads.IsEmpty())
				{
					IC->EntryLanes.Remove(Road);
					Road->bIsIntersectionApproach = false;
					Road->IntersectionController = nullptr;
					L.bIntersectionEntry = false;
				}
				TouchedRoutes.Add(L.Name);
			}
		}
		if (L.bPropsEdited)
		{
			Road->LaneSpeedLimitKmh = L.LimitKmh;
			Road->bOverrideSpeedLimit = true;
			Road->bOpenEnd = L.bOpenEnd;
			Road->bNoPhysicsTraffic = L.bNoPhysics;
			TouchedProps.Add(L.Name);
		}
		if (L.bSidesEdited)
		{
			const auto Side = [this](int32 I) { return Lanes.IsValidIndex(I) && !Lanes[I].bDeleted ? Lanes[I].Actor.Get() : nullptr; };
			Road->LeftParallel = Side(L.Left);
			Road->RightParallel = Side(L.Right);
			// Los que se incorporan apuntan a su destino por la izquierda: no cuentan como carril de la calzada.
			if (!Road->RightParallel) { Road->LaneSide = ETrafficLaneSide::RightMost; }
			else { Road->LaneSide = Road->LeftParallel ? ETrafficLaneSide::Middle : ETrafficLaneSide::LeftMost; }
			TouchedSides.Add(L.Name);
		}
		if (L.bMergeEdited)
		{
			ASplineRoad* Target = Lanes.IsValidIndex(L.MergeTarget) && !Lanes[L.MergeTarget].bDeleted ? Lanes[L.MergeTarget].Actor.Get() : nullptr;
			Road->bIsForcedMergeLane = Target != nullptr;
			Road->MergeTargetLane = Target;
			if (Target)
			{
				// Como las del generador: puede buscar hueco en todo el carril.
				Road->LeftParallel = Target;
				Road->MergeDecisionStartCm = Road->Spline->GetSplineLength();
			}
			TouchedMerges.Add(L.Name);
		}
		if (L.bRingEdited || (L.bEdited && (L.RingIn != INDEX_NONE || L.RingOut != INDEX_NONE)))
		{
			const auto Controller = [this](int32 Ring) { ASplineRoad* A = Lanes.IsValidIndex(Ring) ? Lanes[Ring].Actor.Get() : nullptr; return A ? A->RoundaboutController : nullptr; };
			const auto SetSide = [&](bool bIn, int32 Ring)
			{
				// Conservar el peso de la salida si solo cambia de sitio.
				float Weight = 1.f;
				for (const FTrafficLaneInfo& O : Lanes)
				{
					ASplineRoad* A = O.IsRing() ? O.Actor.Get() : nullptr;
					ATrafficRoundaboutController* RB = A ? A->RoundaboutController : nullptr;
					if (!RB) { continue; }
					if (bIn)
					{
						RB->Entries.RemoveAll([Road](const FRoundaboutEntry& X) { return X.ApproachLane == Road; });
					}
					else
					{
						if (const FRoundaboutExit* Old = RB->Exits.FindByPredicate([Road](const FRoundaboutExit& X) { return X.ExitLane == Road; })) { Weight = Old->Weight; }
						RB->Exits.RemoveAll([Road](const FRoundaboutExit& X) { return X.ExitLane == Road; });
					}
				}
				ATrafficRoundaboutController* RB = Controller(Ring);
				(bIn ? Road->bIsRoundaboutApproach : Road->bIsRoundaboutExit) = RB != nullptr;
				if (!RB) { return; }
				Road->RoundaboutController = RB;
				float S = 0.f;
				NearestOnLane(Ring, bIn ? L.End() : L.Start(), &S);
				if (bIn)
				{
					FRoundaboutEntry X;
					X.ApproachLane = Road;
					X.EntrySOnRing = S;
					RB->Entries.Add(X);
					Road->RoundaboutDecisionStartCm = FMath::Max(Road->RoundaboutDecisionStartCm, Road->RoundaboutStopLineDistanceCm + 3000.f);
				}
				else
				{
					FRoundaboutExit X;
					X.ExitLane = Road;
					X.ExitSOnRing = S;
					X.Weight = Weight;
					RB->Exits.Add(X);
				}
			};
			SetSide(true, L.RingIn);
			SetSide(false, L.RingOut);
			if (!Road->bIsRoundaboutApproach && !Road->bIsRoundaboutExit && !Road->bIsRoundaboutRing)
			{
				Road->RoundaboutController = nullptr;
			}
			if (L.bRingEdited)
			{
				TouchedRings.Add(L.Name);
			}
		}
	}
	Pkg->MarkPackageDirty();
	if (!UEditorLoadingAndSavingUtils::SavePackages({ Pkg }, false))
	{
		OutError = TEXT("No se pudo guardar el mapa de tráfico.");
		return false;
	}
	for (FTrafficLaneInfo& L : Lanes)
	{
		L.ClearEdits();
	}
	if (!WriteSidecar())
	{
		OutError = TEXT("Mapa guardado, pero no se pudo escribir el fichero de ediciones.");
	}
	return true;
}

bool FTrafficNetworkSnapshot::WriteSidecar() const
{
	// Si se vuelve a generar la red desde los datos, estas ediciones se aplican encima.
	TSharedPtr<FJsonObject> Root;
	FString Text;
	if (FFileHelper::LoadFileToString(Text, *SidecarPath()))
	{
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root);
	}
	if (!Root)
	{
		Root = MakeShared<FJsonObject>();
	}
	const auto Section = [&Root](const TCHAR* Name)
	{
		const TSharedPtr<FJsonObject>* Found = nullptr;
		TSharedPtr<FJsonObject> O = Root->TryGetObjectField(Name, Found) ? *Found : MakeShared<FJsonObject>();
		Root->SetObjectField(Name, O);
		return O;
	};
	const auto List = [&Root](const TCHAR* Name)
	{
		TSet<FString> Out;
		const TArray<TSharedPtr<FJsonValue>>* A = nullptr;
		if (Root->TryGetArrayField(Name, A))
		{
			for (const TSharedPtr<FJsonValue>& V : *A) { Out.Add(V->AsString()); }
		}
		return Out;
	};
	const auto SetList = [&Root](const TCHAR* Name, const TSet<FString>& Items)
	{
		TArray<TSharedPtr<FJsonValue>> A;
		for (const FString& S : Items) { A.Add(MakeShared<FJsonValueString>(S)); }
		Root->SetArrayField(Name, A);
	};
	TSharedPtr<FJsonObject> Pts = Section(TEXT("pts")), Next = Section(TEXT("next")), Props = Section(TEXT("props"));
	for (const FTrafficLaneInfo& L : Lanes)
	{
		if (L.bDeleted)
		{
			continue;
		}
		if (TouchedPts.Contains(L.Name))
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (const FVector& P : L.Control)
			{
				TArray<TSharedPtr<FJsonValue>> XYZ;
				for (const double V : { P.X, P.Y, P.Z }) { XYZ.Add(MakeShared<FJsonValueNumber>(FMath::RoundToDouble(V * 10.0) / 10.0)); }
				A.Add(MakeShared<FJsonValueArray>(XYZ));
			}
			Pts->SetArrayField(L.Name, A);
		}
		if (TouchedLinks.Contains(L.Name))
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (const int32 N : L.Next) { A.Add(MakeShared<FJsonValueString>(Lanes[N].Name)); }
			Next->SetArrayField(L.Name, A);
		}
		if (TouchedProps.Contains(L.Name))
		{
			TSharedPtr<FJsonObject> O = MakeShared<FJsonObject>();
			O->SetNumberField(TEXT("speed"), L.LimitKmh);
			O->SetBoolField(TEXT("open_end"), L.bOpenEnd);
			O->SetBoolField(TEXT("sin_fisica"), L.bNoPhysics);
			Props->SetObjectField(L.Name, O);
		}
	}
	TSharedPtr<FJsonObject> RingIn = Section(TEXT("glorieta_entradas")), RingOut = Section(TEXT("glorieta_salidas")), Routes = Section(TEXT("rutas")), Merges = Section(TEXT("incorporaciones"));
	for (const FTrafficLaneInfo& L : Lanes)
	{
		if (!L.bDeleted && TouchedRings.Contains(L.Name))
		{
			RingIn->SetStringField(L.Name, Lanes.IsValidIndex(L.RingIn) ? Lanes[L.RingIn].Name : FString());
			RingOut->SetStringField(L.Name, Lanes.IsValidIndex(L.RingOut) ? Lanes[L.RingOut].Name : FString());
		}
		if (!L.bDeleted && TouchedMerges.Contains(L.Name))
		{
			Merges->SetStringField(L.Name, Lanes.IsValidIndex(L.MergeTarget) ? Lanes[L.MergeTarget].Name : FString());
		}
		if (!L.bDeleted && TouchedRoutes.Contains(L.Name))
		{
			TArray<TSharedPtr<FJsonValue>> A;
			for (const int32 N : L.Next) { A.Add(MakeShared<FJsonValueString>(Lanes[N].Name)); }
			Routes->SetArrayField(L.Name, A);
		}
	}
	TSet<FString> New = List(TEXT("nuevos")), Gone = List(TEXT("borrados"));
	for (const FString& S : Created) { New.Add(S); Gone.Remove(S); }
	for (const FString& S : Deleted)
	{
		if (New.Remove(S) == 0) { Gone.Add(S); }
		Pts->RemoveField(S);
		Next->RemoveField(S);
		Props->RemoveField(S);
		RingIn->RemoveField(S);
		RingOut->RemoveField(S);
		Routes->RemoveField(S);
		Merges->RemoveField(S);
	}
	TSharedPtr<FJsonObject> Sides = Section(TEXT("vecinos"));
	for (const FTrafficLaneInfo& L : Lanes)
	{
		if (!L.bDeleted && TouchedSides.Contains(L.Name))
		{
			const auto Name = [this](int32 I) { return Lanes.IsValidIndex(I) && !Lanes[I].bDeleted ? Lanes[I].Name : FString(); };
			TArray<TSharedPtr<FJsonValue>> A = { MakeShared<FJsonValueString>(Name(L.Left)), MakeShared<FJsonValueString>(Name(L.Right)) };
			Sides->SetArrayField(L.Name, A);
		}
	}
	for (const FString& S : Deleted) { Sides->RemoveField(S); }
	TSet<FString> Free = List(TEXT("sin_cruce"));
	for (const FTrafficLaneInfo& L : Lanes)
	{
		if (!L.bDeleted && L.Junction.IsValid()) { Free.Remove(L.Name); }
	}
	for (const FString& S : TouchedJunctions) { Free.Add(S); }
	for (const FString& S : Deleted) { Free.Remove(S); }
	SetList(TEXT("sin_cruce"), Free);
	SetList(TEXT("nuevos"), New);
	SetList(TEXT("borrados"), Gone);
	Text.Reset();
	FJsonSerializer::Serialize(Root.ToSharedRef(), TJsonWriterFactory<>::Create(&Text));
	return FFileHelper::SaveStringToFile(Text, *SidecarPath(), FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}
