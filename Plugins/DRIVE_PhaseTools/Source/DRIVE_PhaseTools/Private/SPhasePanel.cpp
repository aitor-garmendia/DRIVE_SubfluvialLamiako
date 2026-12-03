#include "SPhasePanel.h"
#include "Editor.h"
#include "EngineUtils.h"
#include "Engine/Selection.h"
#include "GameFramework/Actor.h"
#include "Misc/MessageDialog.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Input/SEditableTextBox.h"
#include "Widgets/Input/SSegmentedControl.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "PhasePanel"

UWorld* SPhasePanel::World() const
{
	return GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
}

void SPhasePanel::Construct(const FArguments& InArgs)
{
	const auto Button = [](const FText& Label, const FText& Tip, TFunction<void()> Fn)
	{
		return SNew(SButton).Text(Label).ToolTipText(Tip).OnClicked_Lambda([Fn] { Fn(); return FReply::Handled(); });
	};

	ChildSlot
	[
		SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 4.f))
			+ SWrapBox::Slot() [ Button(LOCTEXT("Refresh", "Actualizar"), LOCTEXT("RefreshTip", "Vuelve a contar las piezas del mapa"), [this] { Refresh(); }) ]
			+ SWrapBox::Slot()
			[
				SNew(SSegmentedControl<bool>)
				.Value_Lambda([this] { return bPermanent; })
				.OnValueChanged_Lambda([this](bool b) { bPermanent = b; })
				+ SSegmentedControl<bool>::Slot(false).Text(LOCTEXT("ModeView", "Solo mirar")).ToolTip(LOCTEXT("ModeViewTip", "Muestra u oculta en el editor. No cambia el mapa."))
				+ SSegmentedControl<bool>::Slot(true).Text(LOCTEXT("ModeApply", "Aplicar al mapa")).ToolTip(LOCTEXT("ModeApplyTip", "También en la partida y con la colisión. Cambia el mapa; se puede deshacer."))
			]
		]
		// El panel del modo da a cada cosa su alto natural: las listas necesitan uno propio.
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 0.f)
		[
			SNew(SBox).MinDesiredHeight(70.f).MaxDesiredHeight(260.f)
			[
				SAssignNew(PhaseList, SListView<FPhaseItem>).ListItemsSource(&Phases).SelectionMode(ESelectionMode::None)
				.OnGenerateRow(this, &SPhasePanel::MakePhaseRow)
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f)
		[
			SNew(SExpandableArea).InitiallyCollapsed(false).AreaTitle(LOCTEXT("AssignTitle", "Asignar fase"))
			.BodyContent()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(SEditableTextBox).HintText(LOCTEXT("PhaseName", "Elige una fase o escribe una nueva"))
						.Text_Lambda([this] { return FText::FromString(Typed); })
						.OnTextChanged_Lambda([this](const FText& T) { Typed = T.ToString(); })
					]
					+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f, 0.f, 0.f)
					[
						SNew(SComboButton).ToolTipText(LOCTEXT("PickTip", "Fases que ya existen"))
						.OnGetMenuContent_Lambda([this]
						{
							FMenuBuilder Menu(true, nullptr);
							for (const FPhaseItem& P : Phases)
							{
								const FString Name = P->Tag.ToString();
								Menu.AddMenuEntry(FText::FromString(FString::Printf(TEXT("%s   (%d piezas)"), *Name, P->Meshes)), FText::GetEmpty(), FSlateIcon(),
									FUIAction(FExecuteAction::CreateLambda([this, Name] { Typed = Name; })));
							}
							return Menu.MakeWidget();
						})
						.ButtonContent()[ SNew(STextBlock).Text(LOCTEXT("Pick", "Fases")) ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[
					SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
					+ SWrapBox::Slot()
					[
						SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox").Padding(FMargin(8.f, 3.f))
						.ToolTipText(LOCTEXT("PaintTip", "Con esto activo, un clic en una pieza de la vista le pone la fase escrita arriba. Con Mayús, se la quita."))
						.IsChecked_Lambda([this] { return bPaint ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
						.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { bPaint = S == ECheckBoxState::Checked; })
						[ SNew(STextBlock).Text(LOCTEXT("Paint", "Pincel de fase")) ]
					]
					+ SWrapBox::Slot()
					[
						SNew(SCheckBox).ToolTipText(LOCTEXT("ColorsTip", "Dibuja la caja de cada pieza con el color de su fase"))
						.IsChecked_Lambda([this] { return bColors ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
						.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { bColors = S == ECheckBoxState::Checked; bColorsDirty = true; GEditor->RedrawAllViewports(); })
						[ SNew(STextBlock).Text(LOCTEXT("Colors", "Colores por fase")) ]
					]
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[
					SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
					+ SWrapBox::Slot() [ Button(LOCTEXT("ToSel", "A lo seleccionado"), FText::GetEmpty(), [this] { AssignTo(SelectedActors(), TypedPhase()); }) ]
					+ SWrapBox::Slot() [ Button(LOCTEXT("ToFolder", "A toda su carpeta"), LOCTEXT("ToFolderTip", "Todas las piezas de la misma carpeta del Outliner que las seleccionadas"), [this] { AssignTo(SameFolder(), TypedPhase()); }) ]
					+ SWrapBox::Slot() [ Button(LOCTEXT("ToIfc", "A todo su IFC"), LOCTEXT("ToIfcTip", "Todas las piezas que vienen del mismo archivo que las seleccionadas"), [this] { AssignTo(SameSource(), TypedPhase()); }) ]
					+ SWrapBox::Slot() [ Button(LOCTEXT("Clear", "Quitar fase a lo seleccionado"), FText::GetEmpty(), [this] { AssignTo(SelectedActors(), NAME_None); }) ]
				]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 0.f)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
			+ SWrapBox::Slot() [ Button(LOCTEXT("Find", "Buscar conflictos"), LOCTEXT("FindTip", "Piezas invisibles que chocan y piezas con varias fases"), [this] { Search(false); }) ]
			+ SWrapBox::Slot() [ Button(LOCTEXT("FindAll", "Buscar también piezas que se pisan"), LOCTEXT("FindAllTip", "Compara las cajas de las piezas visibles de archivos distintos. Orientativo: puede tardar."), [this] { Search(true); }) ]
			+ SWrapBox::Slot()
			[
				SNew(SSegmentedControl<EPhaseIssue>)
				.Value_Lambda([this] { return ShownType; })
				.OnValueChanged_Lambda([this](EPhaseIssue T) { ShownType = T; ShowIssues(); })
				+ SSegmentedControl<EPhaseIssue>::Slot(EPhaseIssue::InvisibleCollision).Text(LOCTEXT("T0", "Invisibles que chocan"))
				+ SSegmentedControl<EPhaseIssue>::Slot(EPhaseIssue::TwoPhases).Text(LOCTEXT("T1", "Varias fases"))
				+ SSegmentedControl<EPhaseIssue>::Slot(EPhaseIssue::Overlap).Text(LOCTEXT("T2", "Se pisan"))
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("NoCol", "Quitar colisión a las marcadas"))
				.Visibility_Lambda([this] { return ShownType == EPhaseIssue::InvisibleCollision ? EVisibility::Visible : EVisibility::Collapsed; })
				.IsEnabled_Lambda([this] { return IssueList && IssueList->GetNumItemsSelected() > 0; })
				.ToolTipText(LOCTEXT("NoColTip", "Cambia el mapa; se puede deshacer"))
				.OnClicked_Lambda([this]
				{
					TArray<AActor*> Actors;
					for (const FIssueItem& I : IssueList->GetSelectedItems()) { Actors.Add(I->A.Get()); }
					const int32 N = PhaseModel::RemoveCollision(Actors);
					Search(false);
					Status = FText::Format(LOCTEXT("NoColDone", "Colisión quitada a {0} piezas. Guarda el mapa para conservarlo."), N);
					return FReply::Handled();
				})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 4.f)
		[
			SNew(SBox).HeightOverride(420.f)
			[
			SAssignNew(IssueList, SListView<FIssueItem>).ListItemsSource(&Issues).SelectionMode(ESelectionMode::Multi)
			.OnGenerateRow(this, &SPhasePanel::MakeIssueRow)
			.OnMouseButtonDoubleClick_Lambda([](FIssueItem I)
			{
				GEditor->SelectNone(false, true);
				TArray<AActor*> Focus;
				for (AActor* A : { I->A.Get(), I->B.Get() })
				{
					if (A)
					{
						GEditor->SelectActor(A, true, false, true);
						Focus.Add(A);
					}
				}
				GEditor->NoteSelectionChange();
				GEditor->MoveViewportCamerasToActor(Focus, true);
			})
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8.f, 4.f)
		[
			SNew(STextBlock).AutoWrapText(true).Text_Lambda([this] { return Status; })
		]
	];
	Refresh();
}

void SPhasePanel::Refresh()
{
	bColorsDirty = true;
	TMap<FName, bool> Wanted;
	for (const FPhaseItem& P : Phases)
	{
		Wanted.Add(P->Tag, P->bWanted);
	}
	Phases.Reset();
	TSet<FName> Saved;
	if (Wanted.IsEmpty() && PhaseModel::Recall(World(), Saved))
	{
		for (const FName& S : Saved) { Wanted.Add(S, true); }
		int32 Unused = 0;
		for (const FPhaseInfo& I : PhaseModel::Read(World(), Extra, Unused)) { Wanted.FindOrAdd(I.Tag, false); }
	}
	for (const FPhaseInfo& I : PhaseModel::Read(World(), Extra, WithoutPhase))
	{
		FPhaseItem Item = MakeShared<FPhaseInfo>(I);
		if (const bool* W = Wanted.Find(I.Tag))
		{
			Item->bWanted = *W;
		}
		Phases.Add(Item);
	}
	Status = FText::Format(LOCTEXT("Count", "{0} piezas no tienen fase y no cambian nunca."), WithoutPhase);
	if (PhaseList)
	{
		PhaseList->RebuildList();
	}
}

void SPhasePanel::Paint(AActor* Actor, bool bErase)
{
	const FName Phase = bErase ? NAME_None : TypedPhase();
	if (!Actor || (Phase.IsNone() && !bErase))
	{
		Status = LOCTEXT("PaintNoName", "Escribe antes el nombre de la fase.");
		return;
	}
	PhaseModel::Assign({ Actor }, Phase);
	if (!Phase.IsNone())
	{
		Extra.AddUnique(Phase);
	}
	Refresh();
	Status = bErase ? FText::Format(LOCTEXT("Erased", "{0}: sin fase"), FText::FromString(Actor->GetActorLabel()))
		: FText::Format(LOCTEXT("Painted", "{0}: {1}"), FText::FromString(Actor->GetActorLabel()), FText::FromName(Phase));
}

FText SPhasePanel::PaintLabel() const
{
	const FName Phase = TypedPhase();
	return Phase.IsNone() ? LOCTEXT("PaintHelp0", "Pincel: escribe el nombre de la fase en el panel")
		: FText::Format(LOCTEXT("PaintHelp", "Pincel: clic = {0}   Mayús + clic = quitar fase"), FText::FromName(Phase));
}

FLinearColor SPhasePanel::PhaseColor(FName Phase) const
{
	for (int32 i = 0; i < Phases.Num(); ++i)
	{
		if (Phases[i]->Tag == Phase)
		{
			return FLinearColor::MakeFromHSV8((uint8)((i * 67 + 20) % 256), 220, 255);
		}
	}
	return FLinearColor::Gray;
}

void SPhasePanel::GetColored(TArray<TPair<FBox, FLinearColor>>& Out) const
{
	if (!bColors)
	{
		return;
	}
	if (bColorsDirty)
	{
		bColorsDirty = false;
		ColorCache.Reset();
		for (TActorIterator<AActor> It(World()); It; ++It)
		{
			const TArray<FName> P = PhaseModel::PhasesOf(**It);
			if (P.Num() && PhaseModel::IsShown(**It))
			{
				const FBox Box = It->GetComponentsBoundingBox(true);
				if (Box.IsValid)
				{
					ColorCache.Emplace(Box, PhaseColor(P[0]));
				}
			}
		}
	}
	Out = ColorCache;
}

void SPhasePanel::ApplyWanted()
{
	TSet<FName> Wanted;
	for (const FPhaseItem& P : Phases)
	{
		if (P->bWanted)
		{
			Wanted.Add(P->Tag);
		}
	}
	const int32 N = PhaseModel::Apply(World(), Wanted, bPermanent);
	PhaseModel::Remember(World(), Wanted);
	Refresh();
	Status = FText::Format(bPermanent ? LOCTEXT("Applied", "{0} piezas cambiadas en el mapa. Guárdalo para conservarlo.") : LOCTEXT("Viewed", "{0} piezas mostradas u ocultadas. El mapa no cambia."), N);
}

void SPhasePanel::SelectPhase(FName Phase)
{
	GEditor->SelectNone(false, true);
	for (TActorIterator<AActor> It(World()); It; ++It)
	{
		if (PhaseModel::PhasesOf(**It).Contains(Phase))
		{
			GEditor->SelectActor(*It, true, false, true);
		}
	}
	GEditor->NoteSelectionChange();
}

FName SPhasePanel::TypedPhase() const
{
	FString T = Typed.TrimStartAndEnd();
	if (T.IsEmpty())
	{
		return NAME_None;
	}
	if (!T.StartsWith(TEXT("Fase "), ESearchCase::IgnoreCase))
	{
		T = TEXT("Fase ") + T;
	}
	return FName(*T);
}

void SPhasePanel::AssignTo(const TArray<AActor*>& Actors, FName Phase)
{
	if (Actors.IsEmpty())
	{
		Status = LOCTEXT("NoSel", "Selecciona antes alguna pieza.");
		return;
	}
	if (Actors.Num() > 200 && FMessageDialog::Open(EAppMsgType::YesNo, FText::Format(LOCTEXT("Many", "Se van a cambiar {0} piezas. ¿Seguir?"), Actors.Num())) != EAppReturnType::Yes)
	{
		return;
	}
	const int32 N = PhaseModel::Assign(Actors, Phase);
	if (!Phase.IsNone())
	{
		Extra.AddUnique(Phase);
	}
	Refresh();
	Status = FText::Format(LOCTEXT("Assigned", "Fase cambiada en {0} piezas. Guarda el mapa para conservarlo."), N);
}

TArray<AActor*> SPhasePanel::SelectedActors() const
{
	TArray<AActor*> Out;
	GEditor->GetSelectedActors()->GetSelectedObjects<AActor>(Out);
	return Out;
}

TArray<AActor*> SPhasePanel::SameFolder() const
{
	TSet<FName> Folders;
	for (const AActor* A : SelectedActors())
	{
		// Sin carpeta no hay grupo: seria medio mapa.
		if (!A->GetFolderPath().IsNone())
		{
			Folders.Add(A->GetFolderPath());
		}
	}
	TArray<AActor*> Out;
	for (TActorIterator<AActor> It(World()); It; ++It)
	{
		if (Folders.Contains(It->GetFolderPath()))
		{
			Out.Add(*It);
		}
	}
	return Out;
}

TArray<AActor*> SPhasePanel::SameSource() const
{
	TSet<FString> Sources;
	for (const AActor* A : SelectedActors())
	{
		const FString S = PhaseModel::SourceOf(*A);
		if (!S.IsEmpty())
		{
			Sources.Add(S);
		}
	}
	TArray<AActor*> Out;
	for (TActorIterator<AActor> It(World()); It; ++It)
	{
		if (Sources.Contains(PhaseModel::SourceOf(**It)))
		{
			Out.Add(*It);
		}
	}
	return Out;
}

void SPhasePanel::Search(bool bOverlaps)
{
	AllIssues.Reset();
	int32 Count[3] = { 0, 0, 0 };
	for (FPhaseIssue& I : PhaseModel::FindIssues(World(), bOverlaps))
	{
		++Count[(int32)I.Type];
		AllIssues.Add(MakeShared<FPhaseIssue>(I));
	}
	ShowIssues();
	Status = FText::FromString(FString::Printf(TEXT("%d invisibles que chocan, %d con varias fases, %s"), Count[0], Count[1],
		bOverlaps ? *FString::Printf(TEXT("%d parejas que se pisan%s"), Count[2], Count[2] >= 1000 ? TEXT(" (lista cortada)") : TEXT("")) : TEXT("sin buscar piezas que se pisan")));
}

void SPhasePanel::ShowIssues()
{
	Issues.Reset();
	for (const FIssueItem& I : AllIssues)
	{
		if (I->Type == ShownType)
		{
			Issues.Add(I);
		}
	}
	if (IssueList)
	{
		IssueList->ClearSelection();
		IssueList->RequestListRefresh();
	}
}

TSharedRef<ITableRow> SPhasePanel::MakePhaseRow(FPhaseItem Item, const TSharedRef<STableViewBase>& Owner)
{
	return SNew(STableRow<FPhaseItem>, Owner).Padding(3.f)
	[
		SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SCheckBox).ToolTipText(LOCTEXT("ShowPhase", "Mostrar esta fase"))
			.IsChecked_Lambda([Item] { return Item->bWanted ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
			.OnCheckStateChanged_Lambda([this, Item](ECheckBoxState S) { Item->bWanted = S == ECheckBoxState::Checked; ApplyWanted(); })
		]
		+ SHorizontalBox::Slot().FillWidth(1.f).Padding(6.f, 0.f).VAlign(VAlign_Center)
		[
			SNew(STextBlock).Text(FText::FromString(FString::Printf(TEXT("%s   (%d piezas, %d a la vista)"), *Item->Tag.ToString(), Item->Meshes, Item->Shown)))
		]
		+ SHorizontalBox::Slot().AutoWidth()
		[
			SNew(SButton).Text(LOCTEXT("OnlyThis", "Solo esta"))
			.OnClicked_Lambda([this, Item]
			{
				for (const FPhaseItem& P : Phases) { P->bWanted = P == Item; }
				ApplyWanted();
				return FReply::Handled();
			})
		]
		+ SHorizontalBox::Slot().AutoWidth().Padding(4.f, 0.f)
		[
			SNew(SButton).Text(LOCTEXT("SelPhase", "Seleccionar"))
			.OnClicked_Lambda([this, Item] { SelectPhase(Item->Tag); return FReply::Handled(); })
		]
	];
}

TSharedRef<ITableRow> SPhasePanel::MakeIssueRow(FIssueItem Item, const TSharedRef<STableViewBase>& Owner)
{
	const AActor* A = Item->A.Get();
	const FString Text = A ? FString::Printf(TEXT("%s   %s   [%s]"), *A->GetActorLabel(), *Item->Text, *PhaseModel::SourceOf(*A)) : FString(TEXT("(ya no existe)"));
	return SNew(STableRow<FIssueItem>, Owner).Padding(2.f)
	[
		SNew(STextBlock).Text(FText::FromString(Text)).ToolTipText(LOCTEXT("IssueTip", "Doble clic: ir a la pieza"))
	];
}

#undef LOCTEXT_NAMESPACE
