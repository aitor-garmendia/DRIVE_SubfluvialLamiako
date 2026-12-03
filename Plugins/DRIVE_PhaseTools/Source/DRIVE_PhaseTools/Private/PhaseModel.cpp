#include "PhaseModel.h"
#include "PhaseToolsSettings.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopedSlowTask.h"
#include "ScopedTransaction.h"

#define LOCTEXT_NAMESPACE "PhaseModel"

bool PhaseModel::bTouchedByUser = false;

bool PhaseModel::IsPhaseTag(const FName& Tag)
{
	return Tag.ToString().StartsWith(TEXT("Fase "), ESearchCase::IgnoreCase);
}

TArray<FName> PhaseModel::PhasesOf(const AActor& Actor)
{
	TArray<FName> Out;
	for (const FName& T : Actor.Tags)
	{
		if (IsPhaseTag(T))
		{
			Out.AddUnique(T);
		}
	}
	return Out;
}

FString PhaseModel::SourceOf(const AActor& Actor)
{
	if (const UStaticMeshComponent* C = Actor.FindComponentByClass<UStaticMeshComponent>())
	{
		if (const UStaticMesh* M = C->GetStaticMesh())
		{
			TArray<FString> P;
			M->GetOutermost()->GetName().ParseIntoArray(P, TEXT("/"));
			// /Game/IFC/Archivo/Geometries/Malla -> Archivo
			if (P.Num() >= 4 && P[1] == TEXT("IFC"))
			{
				return P[2];
			}
			return P.Num() >= 3 ? P[P.Num() - 2] : FString();
		}
	}
	return FString();
}

bool PhaseModel::IsShown(const AActor& Actor)
{
	if (Actor.IsHidden() || Actor.IsTemporarilyHiddenInEditor(true))
	{
		return false;
	}
	TInlineComponentArray<UStaticMeshComponent*> Meshes(&Actor);
	for (const UStaticMeshComponent* C : Meshes)
	{
		if (C->GetVisibleFlag() && C->GetStaticMesh())
		{
			return true;
		}
	}
	return Meshes.IsEmpty();
}

bool PhaseModel::Collides(const AActor& Actor)
{
	if (!Actor.GetActorEnableCollision())
	{
		return false;
	}
	TInlineComponentArray<UStaticMeshComponent*> Meshes(&Actor);
	for (const UStaticMeshComponent* C : Meshes)
	{
		if (C->GetStaticMesh() && C->BodyInstance.GetCollisionEnabled(false) != ECollisionEnabled::NoCollision)
		{
			return true;
		}
	}
	return false;
}

TArray<FPhaseInfo> PhaseModel::Read(UWorld* World, const TArray<FName>& Extra, int32& OutWithoutPhase)
{
	OutWithoutPhase = 0;
	TMap<FName, FPhaseInfo> Map;
	for (const FName& E : Extra)
	{
		Map.FindOrAdd(E).Tag = E;
	}
	if (World)
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			const bool bMesh = It->FindComponentByClass<UStaticMeshComponent>() != nullptr;
			const TArray<FName> P = PhasesOf(**It);
			if (P.IsEmpty())
			{
				OutWithoutPhase += bMesh ? 1 : 0;
				continue;
			}
			for (const FName& T : P)
			{
				FPhaseInfo& I = Map.FindOrAdd(T);
				I.Tag = T;
				++I.Actors;
				I.Meshes += bMesh ? 1 : 0;
				I.Shown += bMesh && IsShown(**It) ? 1 : 0;
			}
		}
	}
	TArray<FPhaseInfo> Out;
	Map.GenerateValueArray(Out);
	for (FPhaseInfo& I : Out)
	{
		I.bWanted = I.Shown > 0;
	}
	Out.Sort([](const FPhaseInfo& A, const FPhaseInfo& B) { return A.Tag.LexicalLess(B.Tag); });
	return Out;
}

int32 PhaseModel::Apply(UWorld* World, const TSet<FName>& Wanted, bool bPermanent)
{
	if (!World)
	{
		return 0;
	}
	TOptional<FScopedTransaction> Tx;
	if (bPermanent)
	{
		Tx.Emplace(LOCTEXT("ApplyTx", "Aplicar fases de obra"));
	}
	int32 Changed = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		const TArray<FName> P = PhasesOf(**It);
		if (P.IsEmpty())
		{
			continue;
		}
		const bool bShow = P.ContainsByPredicate([&Wanted](const FName& T) { return Wanted.Contains(T); });
		bool bThis = false;
		if (It->IsTemporarilyHiddenInEditor() == bShow)
		{
			It->SetIsTemporarilyHiddenInEditor(!bShow);
			bThis = true;
		}
		if (bPermanent && (It->IsHidden() == bShow || It->GetActorEnableCollision() != bShow))
		{
			It->Modify();
			It->SetActorHiddenInGame(!bShow);
			It->SetActorEnableCollision(bShow);
			bThis = true;
		}
		Changed += bThis ? 1 : 0;
	}
	if (GEditor)
	{
		GEditor->RedrawAllViewports();
	}
	return Changed;
}

void PhaseModel::Remember(UWorld* World, const TSet<FName>& Wanted)
{
	bTouchedByUser = true;
	if (!World)
	{
		return;
	}
	TArray<FString> Names;
	for (const FName& W : Wanted)
	{
		Names.Add(W.ToString());
	}
	UPhaseToolsSettings* Set = GetMutableDefault<UPhaseToolsSettings>();
	Set->ShownPhases.Add(World->GetOutermost()->GetName(), FString::Join(Names, TEXT("|")));
	Set->SaveConfig();
}

bool PhaseModel::Recall(UWorld* World, TSet<FName>& OutWanted)
{
	const FString* Saved = World ? GetDefault<UPhaseToolsSettings>()->ShownPhases.Find(World->GetOutermost()->GetName()) : nullptr;
	if (!Saved)
	{
		return false;
	}
	TArray<FString> Names;
	Saved->ParseIntoArray(Names, TEXT("|"));
	for (const FString& N : Names)
	{
		OutWanted.Add(FName(*N));
	}
	return true;
}

int32 PhaseModel::Assign(const TArray<AActor*>& Actors, FName Phase)
{
	TSet<AActor*> All;
	for (AActor* A : Actors)
	{
		if (A)
		{
			All.Add(A);
			TArray<AActor*> Kids;
			A->GetAttachedActors(Kids, true, true);
			All.Append(Kids);
		}
	}
	const FScopedTransaction Tx(LOCTEXT("AssignTx", "Asignar fase de obra"));
	int32 Changed = 0;
	for (AActor* A : All)
	{
		const TArray<FName> Old = PhasesOf(*A);
		if (Old.Num() == (Phase.IsNone() ? 0 : 1) && (Phase.IsNone() || Old[0] == Phase))
		{
			continue;
		}
		A->Modify();
		A->Tags.RemoveAll([](const FName& T) { return IsPhaseTag(T); });
		if (!Phase.IsNone())
		{
			A->Tags.Add(Phase);
		}
		++Changed;
	}
	return Changed;
}

TArray<FPhaseIssue> PhaseModel::FindIssues(UWorld* World, bool bOverlaps)
{
	TArray<FPhaseIssue> Out;
	if (!World)
	{
		return Out;
	}
	struct FBoxed { AActor* A; FBox Box; FString Source; FName Phase; };
	TArray<FBoxed> Boxes;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* A = *It;
		if (A->GetClass()->GetName().Contains(TEXT("InstancedFoliageActor")) || !A->FindComponentByClass<UStaticMeshComponent>())
		{
			continue;
		}
		const TArray<FName> P = PhasesOf(*A);
		if (P.Num() > 1)
		{
			TArray<FString> S;
			for (const FName& T : P) { S.Add(T.ToString()); }
			Out.Add({ EPhaseIssue::TwoPhases, A, nullptr, TEXT("Tiene varias fases: ") + FString::Join(S, TEXT(", ")) });
		}
		const bool bShown = IsShown(*A);
		if (!bShown && !A->IsTemporarilyHiddenInEditor(true) && Collides(*A))
		{
			Out.Add({ EPhaseIssue::InvisibleCollision, A, nullptr, TEXT("No se ve, pero choca") });
		}
		if (bOverlaps && bShown)
		{
			const FBox Box = A->GetComponentsBoundingBox(true);
			if (Box.IsValid)
			{
				Boxes.Add({ A, Box.ExpandBy(5.0), SourceOf(*A), P.Num() ? P[0] : NAME_None });
			}
		}
	}
	if (!bOverlaps)
	{
		return Out;
	}
	// Piezas visibles de archivos distintos y de la misma fase que ocupan casi la misma caja: probable modelo repetido.
	Boxes.Sort([](const FBoxed& L, const FBoxed& R) { return L.Box.Min.X < R.Box.Min.X; });
	FScopedSlowTask Task(Boxes.Num(), LOCTEXT("Overlap", "Buscando piezas que se pisan..."));
	Task.MakeDialog(true);
	constexpr int32 MaxOverlaps = 1000;
	int32 Found = 0;
	for (int32 i = 0; i < Boxes.Num() && Found < MaxOverlaps; ++i)
	{
		Task.EnterProgressFrame();
		if (Task.ShouldCancel())
		{
			break;
		}
		const FBoxed& L = Boxes[i];
		const double VL = L.Box.GetVolume();
		for (int32 j = i + 1; j < Boxes.Num() && Boxes[j].Box.Min.X <= L.Box.Max.X; ++j)
		{
			const FBoxed& R = Boxes[j];
			if (L.Source == R.Source || L.Phase != R.Phase || !L.Box.Intersect(R.Box))
			{
				continue;
			}
			const double VR = R.Box.GetVolume();
			const double VI = L.Box.Overlap(R.Box).GetVolume();
			const double Share = VI / FMath::Max(1.0, FMath::Max(VL, VR));
			if (Share > 0.6)
			{
				Out.Add({ EPhaseIssue::Overlap, L.A, R.A, FString::Printf(TEXT("Ocupa el mismo sitio (%.0f %%) que %s, de %s"),
					Share * 100.0, *R.A->GetActorLabel(), *R.Source) });
				if (++Found >= MaxOverlaps)
				{
					break;
				}
			}
		}
	}
	return Out;
}

int32 PhaseModel::RemoveCollision(const TArray<AActor*>& Actors)
{
	const FScopedTransaction Tx(LOCTEXT("ColTx", "Quitar colisión a piezas invisibles"));
	int32 N = 0;
	for (AActor* A : Actors)
	{
		if (A && A->GetActorEnableCollision())
		{
			A->Modify();
			A->SetActorEnableCollision(false);
			++N;
		}
	}
	return N;
}

#undef LOCTEXT_NAMESPACE
