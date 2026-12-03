#pragma once

#include "CoreMinimal.h"
#include "PhaseModel.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class UWorld;

/** Panel "Fases de obra". */
class SPhasePanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SPhasePanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** Pincel activo: un clic en una pieza le pone la fase elegida (Mayus: se la quita). */
	bool IsPainting() const { return bPaint; }
	void Paint(AActor* Actor, bool bErase);
	FText PaintLabel() const;
	/** Piezas de las fases marcadas con sus colores, para pintar sus cajas en la vista. */
	void GetColored(TArray<TPair<FBox, FLinearColor>>& Out) const;
	FLinearColor PhaseColor(FName Phase) const;

private:
	using FPhaseItem = TSharedPtr<FPhaseInfo>;
	using FIssueItem = TSharedPtr<FPhaseIssue>;

	void Refresh();
	void ApplyWanted();
	void SelectPhase(FName Phase);
	void AssignTo(const TArray<AActor*>& Actors, FName Phase);
	void Search(bool bOverlaps);
	void ShowIssues();
	TArray<AActor*> SelectedActors() const;
	TArray<AActor*> SameFolder() const;
	TArray<AActor*> SameSource() const;
	FName TypedPhase() const;
	UWorld* World() const;
	TSharedRef<ITableRow> MakePhaseRow(FPhaseItem Item, const TSharedRef<STableViewBase>& Owner);
	TSharedRef<ITableRow> MakeIssueRow(FIssueItem Item, const TSharedRef<STableViewBase>& Owner);

	TArray<FPhaseItem> Phases;
	TArray<FIssueItem> Issues;
	TArray<FIssueItem> AllIssues;
	TArray<FName> Extra;
	TSharedPtr<SListView<FPhaseItem>> PhaseList;
	TSharedPtr<SListView<FIssueItem>> IssueList;
	FString Typed;
	FText Status;
	EPhaseIssue ShownType = EPhaseIssue::InvisibleCollision;
	int32 WithoutPhase = 0;
	bool bPermanent = false;
	bool bPaint = false;
	bool bColors = false;
	mutable TArray<TPair<FBox, FLinearColor>> ColorCache;
	mutable bool bColorsDirty = true;
};
