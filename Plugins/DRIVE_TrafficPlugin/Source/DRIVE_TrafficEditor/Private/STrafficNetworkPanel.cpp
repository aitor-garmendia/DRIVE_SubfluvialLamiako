#include "STrafficNetworkPanel.h"
#include "TrafficEditorSettings.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/TrafficViewSubsystem.h"
#include "Components/LineBatchComponent.h"
#include "Editor.h"
#include "EditorViewportClient.h"
#include "Engine/World.h"
#include "LevelEditorViewport.h"
#include "Misc/MessageDialog.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "Styling/AppStyle.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SCheckBox.h"
#include "Widgets/Input/SSearchBox.h"
#include "Widgets/Input/SSegmentedControl.h"
#include "Widgets/Input/SSpinBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SExpandableArea.h"
#include "Widgets/Layout/SUniformGridPanel.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "TrafficNetworkPanel"

namespace
{
	const FVector Up(0.f, 0.f, 50.f);
	constexpr double PickDegrees = 1.6;

	const TCHAR* KindName(ETrafficLaneKind K)
	{
		switch (K)
		{
		case ETrafficLaneKind::Merge: return TEXT("incorporación");
		case ETrafficLaneKind::Approach: return TEXT("cruce");
		case ETrafficLaneKind::RoundaboutRing: return TEXT("anillo de glorieta");
		case ETrafficLaneKind::RoundaboutLink: return TEXT("entrada o salida de glorieta");
		case ETrafficLaneKind::OpenEnd: return TEXT("sale de la red");
		default: return TEXT("normal");
		}
	}

	class SLaneRow : public SMultiColumnTableRow<TSharedPtr<int32>>
	{
	public:
		SLATE_BEGIN_ARGS(SLaneRow) {}
		SLATE_END_ARGS()

		void Construct(const FArguments&, const TSharedRef<STableViewBase>& Owner, const FTrafficLaneInfo& L)
		{
			Name = L.Name;
			Limit = FString::Printf(TEXT("%.0f"), L.LimitKmh);
			Faults = FString::Join(L.Faults, TEXT("; "));
			SMultiColumnTableRow<TSharedPtr<int32>>::Construct(FSuperRowType::FArguments().Padding(2.f), Owner);
		}

		virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& Column) override
		{
			const FString& S = Column == "Name" ? Name : (Column == "Limit" ? Limit : Faults);
			return SNew(STextBlock).Text(FText::FromString(S)).ToolTipText(FText::FromString(S))
				.ColorAndOpacity(Column == "Faults" ? FLinearColor(1.f, 0.45f, 0.35f) : FLinearColor::White);
		}

	private:
		FString Name, Limit, Faults;
	};
}

// =============================================================================================
// Panel
// =============================================================================================

TSharedRef<SWidget> STrafficNetworkPanel::ToolButton(ETrafficTool Which, const FText& Label, const FText& Tip)
{
	return SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox").Padding(FMargin(4.f, 10.f)).HAlign(HAlign_Center).ToolTipText(Tip)
		.IsChecked_Lambda([this, Which] { return Tool == Which ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
		.OnCheckStateChanged_Lambda([this, Which](ECheckBoxState) { SetTool(Which); })
		[ SNew(STextBlock).Text(Label).Font(FAppStyle::GetFontStyle("NormalFontBold")) ];
}

TSharedRef<SWidget> STrafficNetworkPanel::Check(const FText& Label, const FText& Tip, bool* Value)
{
	return SNew(SCheckBox).ToolTipText(Tip)
		.IsChecked_Lambda([Value] { return *Value ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
		.OnCheckStateChanged_Lambda([this, Value](ECheckBoxState S)
		{
			*Value = S == ECheckBoxState::Checked;
			RefreshList();
			Redraw();
		})
		[ SNew(STextBlock).Text(Label) ];
}

void STrafficNetworkPanel::Construct(const FArguments& InArgs)
{
	CleanupHandle = FWorldDelegates::OnWorldCleanup.AddRaw(this, &STrafficNetworkPanel::OnWorldCleanup);

	ChildSlot
	[
		SNew(SVerticalBox)
		// ---- Herramientas ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f)
		[
			SNew(SUniformGridPanel).SlotPadding(2.f)
			+ SUniformGridPanel::Slot(0, 0) [ ToolButton(ETrafficTool::Move, LOCTEXT("TMove", "Mover"), LOCTEXT("TMoveTip", "Arrastra un carril por cualquier sitio")) ]
			+ SUniformGridPanel::Slot(1, 0) [ ToolButton(ETrafficTool::Connect, LOCTEXT("TConnect", "Conectar"), LOCTEXT("TConnectTip", "Arrastra de un carril a otro. Clic en una marca blanca: quita esa conexión")) ]
			+ SUniformGridPanel::Slot(2, 0) [ ToolButton(ETrafficTool::Draw, LOCTEXT("TDraw", "Dibujar"), LOCTEXT("TDrawTip", "Clic a clic sobre el asfalto. Intro para terminar")) ]
			+ SUniformGridPanel::Slot(3, 0) [ ToolButton(ETrafficTool::Erase, LOCTEXT("TErase", "Borrar"), LOCTEXT("TEraseTip", "Clic en un carril")) ]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8.f, 0.f, 8.f, 4.f)
		[
			SNew(STextBlock).AutoWrapText(true).Text_Lambda([this] { return Hint(); })
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 2.f)
		[
			SNew(SVerticalBox).Visibility_Lambda([this] { return Tool == ETrafficTool::Move ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(2.f, 0.f, 6.f, 0.f) [ SNew(STextBlock).Text(LOCTEXT("Soft", "Tamaño (m)")) ]
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					SNew(SSpinBox<float>).MinValue(0.f).MaxValue(400.f).MinSliderValue(0.f).MaxSliderValue(150.f)
					.ToolTipText(LOCTEXT("SoftTip", "Cuánto carril se mueve contigo. También con las teclas [ y ]"))
					.Value_Lambda([this] { return SoftRadius; })
					.OnValueChanged_Lambda([this](float V) { SoftRadius = V; GEditor->RedrawAllViewports(); })
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 4.f)
			[ Check(LOCTEXT("NeighMove", "Mover también los carriles de al lado"), FText::GetEmpty(), &bMoveNeighbours) ]
		]
		// ---- Acciones ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 4.f)
		[
			SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("Save", "Guardar")).ToolTipText(LOCTEXT("SaveTip", "Guarda solo el mapa de tráfico, con copia del anterior. El mapa principal no cambia."))
				.IsEnabled_Lambda([this] { return Net.HasUnsaved(); })
				.OnClicked_Lambda([this] { SaveEdits(); return FReply::Handled(); })
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("Undo", "Deshacer")).ToolTipText(LOCTEXT("UndoTip", "Ctrl+Z en la vista"))
				.IsEnabled_Lambda([this] { return UndoStack.Num() > 0; })
				.OnClicked_Lambda([this] { Undo(); return FReply::Handled(); })
			]
			+ SWrapBox::Slot()
			[
				SNew(SButton).Text(LOCTEXT("Above", "Ver desde arriba")).OnClicked_Lambda([this] { ViewFromAbove(); return FReply::Handled(); })
			]
			+ SWrapBox::Slot()
			[
				SNew(SCheckBox).Style(FAppStyle::Get(), "ToggleButtonCheckbox").Padding(FMargin(8.f, 3.f))
				.ToolTipText(LOCTEXT("ViewTip", "En la partida: oscurece la escena y tiñe los coches de rojo (parado) a verde (a su velocidad)"))
				.IsChecked_Lambda([] { return UTrafficViewSubsystem::IsTrafficViewEnabled() ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
				.OnCheckStateChanged_Lambda([](ECheckBoxState S) { UTrafficViewSubsystem::SetTrafficViewEnabled(S == ECheckBoxState::Checked); })
				[ SNew(STextBlock).Text(LOCTEXT("View", "Vista de tráfico")) ]
			]
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8.f, 0.f)
		[
			SNew(STextBlock).AutoWrapText(true).ColorAndOpacity(FLinearColor(1.f, 0.8f, 0.35f)).Text_Lambda([this] { return Status; })
		]
		// ---- Carril elegido ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f)
		[
			SNew(SBorder).Padding(8.f).Visibility_Lambda([this] { return Alive(Selected) ? EVisibility::Visible : EVisibility::Collapsed; })
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight() [ SNew(STextBlock).AutoWrapText(true).Text(this, &STrafficNetworkPanel::Details) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 6.f)
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 6.f, 0.f) [ SNew(STextBlock).Text(LOCTEXT("Limit", "Velocidad (km/h)")) ]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(SSpinBox<float>).MinValue(10.f).MaxValue(130.f).Delta(10.f)
						.Value_Lambda([this] { return Alive(Selected) ? Net.Lanes[Selected].LimitKmh : 50.f; })
						.OnValueCommitted_Lambda([this](float V, ETextCommit::Type)
						{
							if (Alive(Selected) && Net.Lanes[Selected].LimitKmh != V && CanEdit())
							{
								PushUndo({ Selected });
								Net.Lanes[Selected].LimitKmh = V;
								Net.Lanes[Selected].bPropsEdited = true;
								AfterEdit(LOCTEXT("LimitSet", "Velocidad cambiada."));
							}
						})
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(8.f, 4.f))
					+ SWrapBox::Slot()
					[
						SNew(SCheckBox).ToolTipText(LOCTEXT("OpenTip", "Los coches desaparecen al llegar al final de este carril"))
						.IsChecked_Lambda([this] { return Alive(Selected) && Net.Lanes[Selected].bOpenEnd ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
						.OnCheckStateChanged_Lambda([this](ECheckBoxState S)
						{
							if (Alive(Selected) && CanEdit())
							{
								PushUndo({ Selected });
								Net.Lanes[Selected].bOpenEnd = S == ECheckBoxState::Checked;
								Net.Lanes[Selected].bPropsEdited = true;
								AfterEdit(LOCTEXT("OpenSet", "Final del carril cambiado."));
							}
						})
						[ SNew(STextBlock).Text(LOCTEXT("Open", "La red acaba aquí")) ]
					]
					+ SWrapBox::Slot() [ SNew(SButton).Text(LOCTEXT("Smooth", "Suavizar")).OnClicked_Lambda([this] { Smooth(); return FReply::Handled(); }) ]
					+ SWrapBox::Slot() [ SNew(SButton).Text(LOCTEXT("Focus", "Ir al carril")).OnClicked_Lambda([this] { FocusLane(Selected); return FReply::Handled(); }) ]
				]
			]
		]
		// ---- Lista y fallos ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 2.f)
		[
			SNew(SExpandableArea).InitiallyCollapsed(true).AreaTitle(LOCTEXT("More", "Lista de carriles y fallos"))
			.BodyContent()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f) [ SNew(STextBlock).Text(this, &STrafficNetworkPanel::Summary) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[
					SNew(SSearchBox).HintText(LOCTEXT("Search", "Buscar carril o fallo"))
					.OnTextChanged_Lambda([this](const FText& T) { Filter = T.ToString(); RefreshList(); })
				]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[ Check(LOCTEXT("Only", "Solo con fallos"), FText::GetEmpty(), &bOnlyFaulty) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f)
				[
					SNew(SBox).HeightOverride(360.f)
					[
						SAssignNew(List, SListView<FItem>).ListItemsSource(&Items).SelectionMode(ESelectionMode::Single)
						.OnGenerateRow(this, &STrafficNetworkPanel::MakeRow)
						.OnSelectionChanged_Lambda([this](FItem I, ESelectInfo::Type Info) { if (I && Info != ESelectInfo::Direct) { Select(*I, false); } })
						.OnMouseButtonDoubleClick_Lambda([this](FItem I) { if (I) { Select(*I, true); } })
						.HeaderRow
						(
							SNew(SHeaderRow)
							+ SHeaderRow::Column("Name").DefaultLabel(LOCTEXT("CName", "Carril")).FillWidth(0.4f)
							+ SHeaderRow::Column("Limit").DefaultLabel(LOCTEXT("CLimit", "km/h")).FillWidth(0.14f)
							+ SHeaderRow::Column("Faults").DefaultLabel(LOCTEXT("CFault", "Fallos")).FillWidth(0.46f)
						)
					]
				]
			]
		]
		// ---- Opciones ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 2.f)
		[
			SNew(SExpandableArea).InitiallyCollapsed(true).AreaTitle(LOCTEXT("Options", "Opciones"))
			.BodyContent()
			[
				SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(10.f, 4.f))
				+ SWrapBox::Slot()
				[
					SNew(SSegmentedControl<EColorMode>).Value_Lambda([this] { return Mode; })
					.OnValueChanged_Lambda([this](EColorMode M) { Mode = M; Redraw(); })
					+ SSegmentedControl<EColorMode>::Slot(EColorMode::Kind).Text(LOCTEXT("ByKind", "Tipo"))
					+ SSegmentedControl<EColorMode>::Slot(EColorMode::Speed).Text(LOCTEXT("BySpeed", "Velocidad"))
					+ SSegmentedControl<EColorMode>::Slot(EColorMode::Faults).Text(LOCTEXT("ByFault", "Fallos"))
				]
				+ SWrapBox::Slot() [ Check(LOCTEXT("Show", "Ver carriles"), FText::GetEmpty(), &bShow) ]
				+ SWrapBox::Slot() [ Check(LOCTEXT("Links", "Ver conexiones"), FText::GetEmpty(), &bLinks) ]
				+ SWrapBox::Slot() [ Check(LOCTEXT("Through", "Ver a través del terreno"), FText::GetEmpty(), &bThrough) ]
				+ SWrapBox::Slot() [ Check(LOCTEXT("Stick", "Pegar al asfalto"), LOCTEXT("StickTip", "La altura la pone el suelo que hay debajo"), &bStickToFloor) ]
				+ SWrapBox::Slot()
				[
					SNew(SCheckBox).ToolTipText(LOCTEXT("PlayTip", "Carga el tráfico cada vez que pulsas Play. No guarda nada."))
					.IsChecked_Lambda([] { return GetDefault<UTrafficEditorSettings>()->bTrafficOnPlay ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
					.OnCheckStateChanged_Lambda([](ECheckBoxState S)
					{
						UTrafficEditorSettings* Set = GetMutableDefault<UTrafficEditorSettings>();
						Set->bTrafficOnPlay = S == ECheckBoxState::Checked;
						Set->SaveConfig();
					})
					[ SNew(STextBlock).Text(LOCTEXT("Play", "Tráfico al dar a Play")) ]
				]
				+ SWrapBox::Slot() [ SNew(SButton).Text(LOCTEXT("Reload", "Volver a leer la red")).OnClicked_Lambda([this] { Reload(); return FReply::Handled(); }) ]
			]
		]
	];
}

STrafficNetworkPanel::~STrafficNetworkPanel()
{
	FWorldDelegates::OnWorldCleanup.Remove(CleanupHandle);
	ClearDrawing();
}

FText STrafficNetworkPanel::Hint() const
{
	switch (Tool)
	{
	case ETrafficTool::Connect:
		return ConnectFrom != INDEX_NONE ? LOCTEXT("HConnect2", "Suelta sobre el carril al que debe seguir.")
			: LOCTEXT("HConnect", "Arrastra de un carril al siguiente. Clic en una marca blanca para quitar esa conexión.");
	case ETrafficTool::Draw:
		return Drawing.Num() ? LOCTEXT("HDraw2", "Sigue marcando. Intro: terminar. Retroceso: quitar el último. Esc: cancelar.")
			: LOCTEXT("HDraw", "Marca el carril clic a clic. Si empiezas o acabas junto a otro, se unen.");
	case ETrafficTool::Erase: return LOCTEXT("HErase", "Clic en el carril que sobra.");
	default: return LOCTEXT("HMove", "Coge un carril por cualquier sitio y arrástralo. [ y ] cambian cuánto se mueve.");
	}
}

void STrafficNetworkPanel::SetTool(ETrafficTool InTool)
{
	Tool = InTool;
	Drawing.Reset();
	ConnectFrom = INDEX_NONE;
	HoverWeights.Reset();
	HoverFrom = HoverTo = INDEX_NONE;
	GEditor->RedrawAllViewports();
}

UWorld* STrafficNetworkPanel::TargetWorld() const
{
	if (!GEditor)
	{
		return nullptr;
	}
	return GEditor->PlayWorld ? GEditor->PlayWorld.Get() : GEditor->GetEditorWorldContext().World();
}

void STrafficNetworkPanel::Reload()
{
	AskToSave();
	Selected = HoverLane = INDEX_NONE;
	UndoStack.Reset();
	Drawing.Reset();
	bDragging = false;
	Status = FText::GetEmpty();
	if (!Net.ReadWorld(TargetWorld()))
	{
		Net.ReadPackage(GetDefault<UTrafficEditorSettings>()->TrafficMap);
	}
	RefreshList();
	Redraw();
}

void STrafficNetworkPanel::RefreshList()
{
	Items.Reset();
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		const FTrafficLaneInfo& L = Net.Lanes[i];
		if (L.bDeleted || (bOnlyFaulty && L.Faults.IsEmpty()))
		{
			continue;
		}
		if (!Filter.IsEmpty() && !L.Name.Contains(Filter) && !FString::Join(L.Faults, TEXT(" ")).Contains(Filter))
		{
			continue;
		}
		Items.Add(MakeShared<int32>(i));
	}
	Items.Sort([this](const FItem& A, const FItem& B)
	{
		const FTrafficLaneInfo& LA = Net.Lanes[*A];
		const FTrafficLaneInfo& LB = Net.Lanes[*B];
		return LA.Faults.Num() != LB.Faults.Num() ? LA.Faults.Num() > LB.Faults.Num() : LA.Name < LB.Name;
	});
	if (List)
	{
		List->RebuildList();
	}
}

void STrafficNetworkPanel::ClearDrawing()
{
	if (Lines)
	{
		Lines->Flush();
		if (Lines->IsRegistered())
		{
			Lines->UnregisterComponent();
		}
		Lines.Reset();
	}
	LinesWorld.Reset();
	if (GEditor)
	{
		GEditor->RedrawAllViewports(false);
	}
}

void STrafficNetworkPanel::OnWorldCleanup(UWorld* World, bool, bool)
{
	if (Lines && LinesWorld.Get() == World)
	{
		ClearDrawing();
	}
}

FLinearColor STrafficNetworkPanel::LaneColor(const FTrafficLaneInfo& L) const
{
	if (Mode == EColorMode::Faults)
	{
		return L.Faults.Num() ? FLinearColor(1.f, 0.05f, 0.05f) : FLinearColor(0.12f, 0.3f, 0.16f);
	}
	if (Mode == EColorMode::Speed)
	{
		return UTrafficViewSubsystem::SpeedColor((L.LimitKmh - 20.f) / 80.f);
	}
	switch (L.Kind)
	{
	case ETrafficLaneKind::Merge: return FLinearColor(0.8f, 0.1f, 0.9f);
	case ETrafficLaneKind::Approach: return FLinearColor(1.f, 0.55f, 0.05f);
	case ETrafficLaneKind::RoundaboutRing: return FLinearColor(1.f, 0.9f, 0.05f);
	case ETrafficLaneKind::RoundaboutLink: return FLinearColor(0.75f, 0.8f, 0.1f);
	case ETrafficLaneKind::OpenEnd: return FLinearColor(0.5f, 0.5f, 0.5f);
	default: return FLinearColor(0.05f, 0.45f, 1.f);
	}
}

FVector STrafficNetworkPanel::LinkMark(int32 From, int32 To) const
{
	// Un poco dentro del carril siguiente: asi las salidas de una bifurcacion no caen todas en el mismo punto.
	const FTrafficLaneInfo& B = Net.Lanes[To];
	if (B.Points.Num() < 2)
	{
		return B.Start();
	}
	if (B.Kind == ETrafficLaneKind::RoundaboutRing)
	{
		return Net.Lanes[From].End();
	}
	float D = 0.f;
	for (int32 i = 1; i < B.Points.Num(); ++i)
	{
		D += FVector::Dist(B.Points[i], B.Points[i - 1]);
		if (D >= FMath::Min(700.f, B.LengthCm * 0.4f))
		{
			return B.Points[i];
		}
	}
	return B.Points.Last();
}

void STrafficNetworkPanel::Redraw()
{
	UWorld* World = TargetWorld();
	if (!World || Net.Lanes.IsEmpty())
	{
		return;
	}
	if (!Lines || LinesWorld.Get() != World)
	{
		ClearDrawing();
		Lines.Reset(NewObject<ULineBatchComponent>(GetTransientPackage()));
		Lines->RegisterComponentWithWorld(World);
		LinesWorld = World;
	}
	Lines->Flush();
	TArray<FBatchedLine> Batch;
	const uint8 Depth = bThrough ? SDPG_Foreground : SDPG_World;
	const auto Add = [&Batch, Depth](const FVector& A, const FVector& B, const FLinearColor& C, float Thick) { Batch.Emplace(A, B, C, -1.f, Thick, Depth); };
	const auto Arrow = [&Add](const FVector& A, const FVector& B, const FLinearColor& C, float Thick, float Head)
	{
		Add(A, B, C, Thick);
		const FVector D = (B - A).GetSafeNormal();
		const FVector R = FVector::CrossProduct(D, FVector::UpVector);
		Add(B, B - D * Head + R * Head * 0.5f, C, Thick);
		Add(B, B - D * Head - R * Head * 0.5f, C, Thick);
	};
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		const FTrafficLaneInfo& L = Net.Lanes[i];
		if (L.bDeleted || !bShow || (bOnlyFaulty && L.Faults.IsEmpty()) || L.Points.Num() < 2)
		{
			continue;
		}
		const FLinearColor C = LaneColor(L);
		for (int32 k = 1; k < L.Points.Num(); ++k)
		{
			Add(L.Points[k - 1] + Up, L.Points[k] + Up, C, 26.f);
		}
		// Sentido de la marcha cada 60 m.
		for (int32 k = FMath::Min(6, L.Points.Num() - 1); k < L.Points.Num(); k += 15)
		{
			Arrow(L.Points[k - 1] + Up, L.Points[k] + Up, C, 26.f, 220.f);
		}
		if (!bLinks)
		{
			continue;
		}
		for (const int32 N : L.Next)
		{
			const FVector M = LinkMark(i, N);
			if (L.Kind != ETrafficLaneKind::RoundaboutRing && FVector::Dist(L.End(), M) > 100.f)
			{
				Arrow(L.End() + Up * 2.f, M + Up * 2.f, FLinearColor::White, 8.f, 120.f);
			}
		}
		if (Alive(L.MergeTarget))
		{
			const FTrafficLaneInfo& T = Net.Lanes[L.MergeTarget];
			FVector To = T.Points[0];
			for (const FVector& P : T.Points)
			{
				if (FVector::DistSquared(P, L.End()) < FVector::DistSquared(To, L.End())) { To = P; }
			}
			Arrow(L.End() + Up * 2.f, To + Up * 2.f, FLinearColor(0.8f, 0.1f, 0.9f), 10.f, 140.f);
		}
	}
	Lines->DrawLines(Batch);
	GEditor->RedrawAllViewports(false);
}

void STrafficNetworkPanel::Select(int32 InLane, bool bFocus)
{
	if (!Alive(InLane))
	{
		return;
	}
	Selected = InLane;
	for (const FItem& I : Items)
	{
		if (*I == InLane && List)
		{
			List->SetSelection(I, ESelectInfo::Direct);
			List->RequestScrollIntoView(I);
			break;
		}
	}
	GEditor->RedrawAllViewports();
	if (bFocus)
	{
		FocusLane(InLane);
	}
}

void STrafficNetworkPanel::FocusLane(int32 InLane) const
{
	if (Alive(InLane) && GCurrentLevelEditingViewportClient)
	{
		// Desde arriba y en diagonal: encuadrar sin mas dejaba la camara bajo el terreno.
		const FBox Box = FBox(Net.Lanes[InLane].Points);
		const float Dist = FMath::Clamp((float)Box.GetSize().Size() * 0.55f, 3000.f, 40000.f);
		const FRotator Rot(-60.f, GCurrentLevelEditingViewportClient->GetViewRotation().Yaw, 0.f);
		GCurrentLevelEditingViewportClient->SetViewRotation(Rot);
		GCurrentLevelEditingViewportClient->SetViewLocation(Net.Lanes[InLane].Mid() - Rot.Vector() * Dist);
		GCurrentLevelEditingViewportClient->Invalidate();
	}
}

void STrafficNetworkPanel::ViewFromAbove() const
{
	FLevelEditorViewportClient* V = GCurrentLevelEditingViewportClient;
	if (!V)
	{
		return;
	}
	// Sobre el carril elegido o, si no hay, sobre lo que se esta mirando.
	FVector Center = Alive(Selected) ? (HoverLane == Selected ? HoverPoint : Net.Lanes[Selected].Mid()) : V->GetViewLocation();
	if (!Alive(Selected))
	{
		FVector G;
		if (Ground(V->GetViewLocation(), V->GetViewRotation().Vector(), G)) { Center = G; }
	}
	V->SetViewRotation(FRotator(-89.9f, 0.f, 0.f));
	V->SetViewLocation(Center + FVector(0.f, 0.f, 9000.f));
	V->Invalidate();
}

FText STrafficNetworkPanel::Summary() const
{
	return FText::FromString(FString::Printf(TEXT("%s: %d carriles, %d conexiones, %d con fallos"), *Net.Source, Net.NumLanes, Net.NumLinks, Net.NumFaulty));
}

FText STrafficNetworkPanel::Details() const
{
	if (!Alive(Selected))
	{
		return FText::GetEmpty();
	}
	const FTrafficLaneInfo& L = Net.Lanes[Selected];
	const auto Names = [this](const TArray<int32>& Ids)
	{
		TArray<FString> S;
		for (const int32 I : Ids) { S.Add(Net.Lanes[I].Name); }
		return S.Num() ? FString::Join(S, TEXT(", ")) : FString(TEXT("ninguno"));
	};
	FString T = FString::Printf(TEXT("%s (%s), %.0f m\nViene de: %s\nSigue por: %s"), *L.Name, KindName(L.Kind), L.LengthCm / 100.f, *Names(L.Prev), *Names(L.Next));
	if (Alive(L.Left) || Alive(L.Right))
	{
		T += FString::Printf(TEXT("\nAl lado: %s%s%s"), Alive(L.Left) ? *Net.Lanes[L.Left].Name : TEXT(""), Alive(L.Left) && Alive(L.Right) ? TEXT(", ") : TEXT(""),
			Alive(L.Right) ? *Net.Lanes[L.Right].Name : TEXT(""));
	}
	if (Alive(L.MergeTarget)) { T += TEXT("\nSe incorpora a: ") + Net.Lanes[L.MergeTarget].Name; }
	if (!L.Rule.IsEmpty()) { T += TEXT("\nSeñal: ") + L.Rule; }
	if (L.Faults.Num()) { T += TEXT("\nFallos: ") + FString::Join(L.Faults, TEXT("; ")); }
	return FText::FromString(T);
}

TSharedRef<ITableRow> STrafficNetworkPanel::MakeRow(FItem Item, const TSharedRef<STableViewBase>& Owner)
{
	return SNew(SLaneRow, Owner, Net.Lanes[*Item]);
}

// =============================================================================================
// Raton
// =============================================================================================

bool STrafficNetworkPanel::Ground(const FVector& Origin, const FVector& Direction, FVector& Out) const
{
	UWorld* World = TargetWorld();
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(TrafficLaneGround), true);
	if (World && World->LineTraceSingleByChannel(Hit, Origin, Origin + Direction * 1000000.0, ECC_Visibility, Q))
	{
		Out = Hit.ImpactPoint;
		return true;
	}
	return false;
}

int32 STrafficNetworkPanel::LaneUnder(const FVector& Origin, const FVector& Direction, FVector& OutPoint) const
{
	// Angulo entre el rayo y el carril: equivale a distancia en pantalla.
	int32 Best = INDEX_NONE;
	double BestCos = FMath::Cos(FMath::DegreesToRadians(PickDegrees));
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		const FTrafficLaneInfo& L = Net.Lanes[i];
		if (L.bDeleted || !bShow || (bOnlyFaulty && L.Faults.IsEmpty()))
		{
			continue;
		}
		for (int32 k = 1; k < L.Points.Num(); ++k)
		{
			// Descarte rapido: el tramo mide como mucho unos metros.
			const FVector ToMid = L.Points[k] - Origin;
			const double Len0 = ToMid.Size();
			if (Len0 > 3000.0 && FVector::DotProduct(ToMid / Len0, Direction) < 0.97)
			{
				continue;
			}
			FVector OnRay, OnLane;
			FMath::SegmentDistToSegmentSafe(Origin, Origin + Direction * 1000000.0, L.Points[k - 1] + Up, L.Points[k] + Up, OnRay, OnLane);
			const FVector D = OnLane - Origin;
			const double Len = D.Size();
			if (Len < 100.0)
			{
				continue;
			}
			const double Cos = FVector::DotProduct(D / Len, Direction);
			if (Cos > BestCos)
			{
				BestCos = Cos;
				Best = i;
				OutPoint = OnLane - Up;
			}
		}
	}
	return Best;
}

bool STrafficNetworkPanel::LinkUnder(const FVector& Origin, const FVector& Direction, int32& OutFrom, int32& OutTo) const
{
	double BestCos = FMath::Cos(FMath::DegreesToRadians(1.0));
	OutFrom = OutTo = INDEX_NONE;
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		if (!Alive(i))
		{
			continue;
		}
		for (const int32 N : Net.Lanes[i].Next)
		{
			const FVector D = LinkMark(i, N) + Up * 2.f - Origin;
			const double Len = D.Size();
			const double Cos = Len > 100.0 ? FVector::DotProduct(D / Len, Direction) : -1.0;
			if (Cos > BestCos)
			{
				BestCos = Cos;
				OutFrom = i;
				OutTo = N;
			}
		}
	}
	return OutFrom != INDEX_NONE;
}

int32 STrafficNetworkPanel::EndNear(const FVector& P, bool bStart, float MaxCm, int32 Except) const
{
	int32 Best = INDEX_NONE;
	float BestD = MaxCm;
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		if (!Alive(i) || i == Except || Net.Lanes[i].bClosed)
		{
			continue;
		}
		const float D = FVector::Dist(bStart ? Net.Lanes[i].Start() : Net.Lanes[i].End(), P);
		if (D < BestD)
		{
			BestD = D;
			Best = i;
		}
	}
	return Best;
}

int32 STrafficNetworkPanel::NearestControl(int32 Lane, const FVector& P) const
{
	const TArray<FVector>& C = Net.Lanes[Lane].Control;
	int32 Best = 0;
	for (int32 i = 1; i < C.Num(); ++i)
	{
		if (FVector::DistSquared(C[i], P) < FVector::DistSquared(C[Best], P)) { Best = i; }
	}
	return Best;
}

void STrafficNetworkPanel::Hover(const FVector& Origin, const FVector& Direction)
{
	if (bDragging)
	{
		return;
	}
	HoverLane = LaneUnder(Origin, Direction, HoverPoint);
	HoverWeights.Reset();
	HoverFrom = HoverTo = INDEX_NONE;
	if (Tool == ETrafficTool::Move && HoverLane != INDEX_NONE)
	{
		GatherWeights(HoverLane, NearestControl(HoverLane, HoverPoint), HoverWeights);
	}
	if (Tool == ETrafficTool::Connect && ConnectFrom == INDEX_NONE)
	{
		LinkUnder(Origin, Direction, HoverFrom, HoverTo);
	}
	if (Tool == ETrafficTool::Draw || ConnectFrom != INDEX_NONE)
	{
		bCursorOnGround = Ground(Origin, Direction, CursorGround);
	}
}

bool STrafficNetworkPanel::CanEdit()
{
	if (GEditor->PlayWorld)
	{
		Status = LOCTEXT("InPlay", "Para la partida antes de cambiar carriles.");
		return false;
	}
	return true;
}

bool STrafficNetworkPanel::Press(const FVector& Origin, const FVector& Direction, bool bDoubleClick)
{
	bDragging = false;
	Hover(Origin, Direction);
	if (HoverLane != INDEX_NONE && Tool != ETrafficTool::Draw)
	{
		Select(HoverLane, false);
	}
	if (Tool != ETrafficTool::Move && !CanEdit())
	{
		return true;
	}
	switch (Tool)
	{
	case ETrafficTool::Move:
		if (HoverLane != INDEX_NONE && CanEdit())
		{
			DragGrab = HoverPoint;
			MoveBegin(HoverLane, NearestControl(HoverLane, HoverPoint));
		}
		break;
	case ETrafficTool::Connect:
		if (HoverFrom != INDEX_NONE)
		{
			Disconnect(HoverFrom, HoverTo);
			HoverFrom = HoverTo = INDEX_NONE;
		}
		else
		{
			ConnectFrom = HoverLane;
		}
		break;
	case ETrafficTool::Draw:
		if (bDoubleClick)
		{
			FinishDrawing();
		}
		else if (Ground(Origin, Direction, CursorGround))
		{
			// Iman: el primer punto al final de un carril, los demas al comienzo de otro.
			const int32 Near = EndNear(CursorGround, Drawing.Num() > 0, 400.f, INDEX_NONE);
			const FVector P = Near == INDEX_NONE ? CursorGround : (Drawing.Num() > 0 ? Net.Lanes[Near].Start() : Net.Lanes[Near].End());
			if (Drawing.IsEmpty() || FVector::Dist(Drawing.Last(), P) > 100.f)
			{
				Drawing.Add(P);
			}
		}
		break;
	case ETrafficTool::Erase:
		if (HoverLane != INDEX_NONE)
		{
			Erase(HoverLane);
		}
		break;
	}
	return true;
}

void STrafficNetworkPanel::Drag(const FVector& Origin, const FVector& Direction)
{
	if (bDragging)
	{
		// Sobre el plano horizontal del punto cogido; cerca del horizonte no se deja que salte.
		if (Direction.Z < -0.02 && Origin.Z > DragGrab.Z)
		{
			const FVector P = Origin + Direction * ((DragGrab.Z - Origin.Z) / Direction.Z);
			MoveTo((P - DragGrab).GetClampedToMaxSize(30000.0));
		}
		return;
	}
	if (Tool == ETrafficTool::Connect && ConnectFrom != INDEX_NONE)
	{
		HoverLane = LaneUnder(Origin, Direction, HoverPoint);
		bCursorOnGround = Ground(Origin, Direction, CursorGround);
	}
}

void STrafficNetworkPanel::Release(const FVector& Origin, const FVector& Direction)
{
	if (bDragging)
	{
		MoveEnd();
	}
	if (Tool == ETrafficTool::Connect && ConnectFrom != INDEX_NONE)
	{
		const int32 From = ConnectFrom;
		ConnectFrom = INDEX_NONE;
		HoverLane = LaneUnder(Origin, Direction, HoverPoint);
		if (HoverLane != INDEX_NONE && HoverLane != From)
		{
			Connect(From, HoverLane);
		}
	}
}

bool STrafficNetworkPanel::Key(const FKey& InKey, bool bCtrl)
{
	if (InKey == EKeys::Z && bCtrl)
	{
		Undo();
		return true;
	}
	if (InKey == EKeys::S && bCtrl && Net.HasUnsaved())
	{
		SaveEdits();
		return true;
	}
	if (InKey == EKeys::LeftBracket || InKey == EKeys::RightBracket)
	{
		SoftRadius = FMath::Clamp(SoftRadius * (InKey == EKeys::LeftBracket ? 0.8f : 1.25f), 2.f, 400.f);
		if (Alive(HoverLane) && Tool == ETrafficTool::Move) { GatherWeights(HoverLane, NearestControl(HoverLane, HoverPoint), HoverWeights); }
		return true;
	}
	if (InKey == EKeys::Escape)
	{
		if (Drawing.Num()) { Drawing.Reset(); }
		else if (bDragging) { MoveTo(FVector::ZeroVector); MoveEnd(); }
		else { Selected = INDEX_NONE; }
		ConnectFrom = INDEX_NONE;
		GEditor->RedrawAllViewports();
		return true;
	}
	if (Tool == ETrafficTool::Draw && Drawing.Num())
	{
		if (InKey == EKeys::Enter) { FinishDrawing(); return true; }
		if (InKey == EKeys::BackSpace) { Drawing.Pop(); GEditor->RedrawAllViewports(); return true; }
	}
	if (InKey == EKeys::Delete && Alive(Selected) && CanEdit())
	{
		Erase(Selected);
		return true;
	}
	return false;
}

// =============================================================================================
// Edicion
// =============================================================================================

void STrafficNetworkPanel::PushUndo(const TArray<int32>& InLanes)
{
	TArray<FUndo> Step;
	for (const int32 L : InLanes)
	{
		if (Net.Lanes.IsValidIndex(L))
		{
			Step.Add({ L, Net.Lanes[L] });
		}
	}
	UndoStack.Add(MoveTemp(Step));
	if (UndoStack.Num() > 100)
	{
		UndoStack.RemoveAt(0);
	}
}

void STrafficNetworkPanel::Undo()
{
	if (UndoStack.IsEmpty() || bDragging)
	{
		return;
	}
	for (const FUndo& U : UndoStack.Pop())
	{
		if (Net.Lanes.IsValidIndex(U.Lane))
		{
			// El actor es el que haya ahora: si se guardo entretanto, puede haberse creado o borrado.
			const TWeakObjectPtr<ASplineRoad> Actor = Net.Lanes[U.Lane].Actor;
			Net.Lanes[U.Lane] = U.Info;
			Net.Lanes[U.Lane].Actor = Actor;
			if (bSavedSinceUndo)
			{
				Net.Lanes[U.Lane].bEdited = Net.Lanes[U.Lane].bLinksEdited = Net.Lanes[U.Lane].bPropsEdited = true;
			}
		}
	}
	AfterEdit(LOCTEXT("Undone", "Deshecho."));
}

void STrafficNetworkPanel::AfterEdit(const FText& Message)
{
	Net.Recheck();
	if (!Alive(Selected)) { Selected = INDEX_NONE; }
	if (!Alive(HoverLane)) { HoverLane = INDEX_NONE; }
	HoverWeights.Reset();
	RefreshList();
	Redraw();
	Status = Net.HasUnsaved() ? FText::Format(LOCTEXT("Unsaved", "{0} Sin guardar."), Message) : Message;
}

void STrafficNetworkPanel::SaveEdits()
{
	if (!CanEdit())
	{
		return;
	}
	FString Error;
	if (Net.Save(Error))
	{
		bSavedSinceUndo = true;
		AfterEdit(Error.IsEmpty() ? LOCTEXT("Saved", "Guardado. El próximo Play ya lo usa.") : FText::FromString(Error));
	}
	else
	{
		Status = FText::FromString(Error);
	}
}

void STrafficNetworkPanel::AskToSave()
{
	if (Net.HasUnsaved() && !GEditor->PlayWorld
		&& FMessageDialog::Open(EAppMsgType::YesNo, LOCTEXT("Ask", "Hay cambios en los carriles sin guardar. ¿Guardarlos?")) == EAppReturnType::Yes)
	{
		SaveEdits();
	}
}

float STrafficNetworkPanel::FloorZ(const FVector& P, float Default) const
{
	UWorld* World = TargetWorld();
	if (!World)
	{
		return Default;
	}
	// Cerca de la altura que tenia: en un paso a distinto nivel no salta al puente de arriba ni al tunel de abajo.
	FHitResult Hit;
	FCollisionQueryParams Q(SCENE_QUERY_STAT(TrafficLaneFloor), true);
	const FVector A(P.X, P.Y, Default + 150.f), B(P.X, P.Y, Default - 250.f);
	return World->LineTraceSingleByChannel(Hit, A, B, ECC_WorldStatic, Q) ? Hit.ImpactPoint.Z : Default;
}

void STrafficNetworkPanel::GatherWeights(int32 InLane, int32 InPoint, TMap<int32, TArray<float>>& Out) const
{
	Out.Reset();
	if (!Alive(InLane) || !Net.Lanes[InLane].Control.IsValidIndex(InPoint))
	{
		return;
	}
	const float Radius = FMath::Max(1.f, SoftRadius * 100.f);
	// Start: distancia ya recorrida hasta el punto (para seguir por el carril conectado sin cortar la caida).
	const auto AddFrom = [this, &Out, Radius](int32 Lane, int32 Point, float Start, bool bForward, bool bBackward)
	{
		const TArray<FVector>& C = Net.Lanes[Lane].Control;
		TArray<float>& W = Out.FindOrAdd(Lane);
		if (W.Num() != C.Num())
		{
			W.Init(0.f, C.Num());
		}
		const auto Set = [&W, Radius](int32 i, float D) { W[i] = FMath::Max(W[i], D <= Radius ? FMath::Square(FMath::Cos(D / Radius * HALF_PI)) : 0.f); };
		Set(Point, Start);
		float D = Start;
		for (int32 i = Point + 1; bForward && i < C.Num() && D <= Radius; ++i) { D += FVector::Dist(C[i], C[i - 1]); Set(i, D); }
		const float AtEnd = D;
		D = Start;
		for (int32 i = Point - 1; bBackward && i >= 0 && D <= Radius; --i) { D += FVector::Dist(C[i], C[i + 1]); Set(i, D); }
		return TPair<float, float>(D, AtEnd);
	};
	TArray<TTuple<int32, float, float>> Group;
	{
		const TPair<float, float> R = AddFrom(InLane, InPoint, 0.f, true, true);
		Group.Emplace(InLane, R.Key, R.Value);
	}
	if (bMoveNeighbours)
	{
		const FVector H = Net.Lanes[InLane].Control[InPoint];
		for (int32 Dir = 0; Dir < 2; ++Dir)
		{
			int32 L = InLane;
			for (int32 Guard = 0; Guard < 6; ++Guard)
			{
				L = Dir == 0 ? Net.Lanes[L].Left : Net.Lanes[L].Right;
				if (!Alive(L) || Out.Contains(L)) { break; }
				const int32 P = NearestControl(L, H);
				if (FVector::Dist2D(Net.Lanes[L].Control[P], H) > 1800.f) { break; }
				const TPair<float, float> R = AddFrom(L, P, 0.f, true, true);
				Group.Emplace(L, R.Key, R.Value);
			}
		}
	}
	// Lo conectado acompana: el carril siguiente y el anterior siguen la misma curva de caida.
	for (int32 g = 0; g < Group.Num() && g < 24; ++g)
	{
		const int32 Lane = Group[g].Get<0>();
		const float ToStart = Group[g].Get<1>(), ToEnd = Group[g].Get<2>();
		const FTrafficLaneInfo& A = Net.Lanes[Lane];
		if (A.bClosed) { continue; }
		const auto Follow = [this, &AddFrom, &Group, &Out](const FVector& End, float D, float MaxD, const TArray<int32>& Others)
		{
			if (D > MaxD) { return; }
			for (const int32 O : Others)
			{
				if (Out.Contains(O) || !Alive(O) || Net.Lanes[O].bClosed) { continue; }
				const TArray<FVector>& C = Net.Lanes[O].Control;
				const bool bAtStart = FVector::Dist(C[0], End) < 60.f;
				if (bAtStart || FVector::Dist(C.Last(), End) < 60.f)
				{
					const TPair<float, float> R = AddFrom(O, bAtStart ? 0 : C.Num() - 1, D, bAtStart, !bAtStart);
					Group.Emplace(O, bAtStart ? BIG_NUMBER : R.Key, bAtStart ? R.Value : BIG_NUMBER);
				}
			}
		};
		TArray<int32> AtStart = A.Prev, AtEnd = A.Next;
		// Los que salen del mismo punto (bifurcacion) o llegan a el (incorporacion) tambien.
		for (const int32 P : A.Prev) { for (const int32 N : Net.Lanes[P].Next) { if (N != Lane) { AtStart.AddUnique(N); } } }
		for (const int32 N : A.Next) { for (const int32 P : Net.Lanes[N].Prev) { if (P != Lane) { AtEnd.AddUnique(P); } } }
		Follow(A.Control[0], ToStart, Radius, AtStart);
		Follow(A.Control.Last(), ToEnd, Radius, AtEnd);
	}
}

void STrafficNetworkPanel::MoveBegin(int32 InLane, int32 InPoint)
{
	GatherWeights(InLane, InPoint, DragWeights);
	if (DragWeights.IsEmpty())
	{
		return;
	}
	bDragging = true;
	DragLane = InLane;
	DragPoint = InPoint;
	DragTotal = FVector::ZeroVector;
	DragStart.Reset();
	DragFloor.Reset();
	TArray<int32> Ids;
	DragWeights.GetKeys(Ids);
	PushUndo(Ids);
	for (const TPair<int32, TArray<float>>& W : DragWeights)
	{
		const FTrafficLaneInfo& L = Net.Lanes[W.Key];
		DragStart.Add(W.Key, L.Control);
		TArray<float>& Over = DragFloor.Add(W.Key);
		for (int32 i = 0; i < L.Control.Num(); ++i)
		{
			// Altura de cada punto sobre su suelo, para conservarla al moverlo.
			Over.Add(W.Value[i] > 0.f ? L.Control[i].Z - FloorZ(L.Control[i], L.Control[i].Z) : 0.f);
		}
	}
}

void STrafficNetworkPanel::MoveTo(const FVector& Total)
{
	if (!bDragging)
	{
		return;
	}
	DragTotal = Total;
	for (const TPair<int32, TArray<float>>& W : DragWeights)
	{
		FTrafficLaneInfo& L = Net.Lanes[W.Key];
		const TArray<FVector>& Start = DragStart[W.Key];
		for (int32 i = 0; i < L.Control.Num(); ++i)
		{
			if (W.Value[i] > 0.f)
			{
				FVector P = Start[i] + DragTotal * W.Value[i];
				if (bStickToFloor)
				{
					P.Z = FloorZ(FVector(P.X, P.Y, Start[i].Z), Start[i].Z) + DragFloor[W.Key][i];
				}
				L.Control[i] = P;
			}
		}
		L.bEdited = true;
		FTrafficNetworkSnapshot::Resample(L);
	}
}

void STrafficNetworkPanel::MoveEnd()
{
	if (!bDragging)
	{
		return;
	}
	bDragging = false;
	if (DragTotal.Size() < 5.0)
	{
		// Solo se ha pulsado: no es un cambio.
		for (const FUndo& U : UndoStack.Pop())
		{
			Net.Lanes[U.Lane] = U.Info;
		}
		return;
	}
	FText Extra;
	FTrafficLaneInfo& L = Net.Lanes[DragLane];
	// Iman: un extremo suelto que se deja junto a otro carril se une a el.
	const bool bLast = DragPoint == L.Control.Num() - 1, bFirst = DragPoint == 0;
	if (!L.bClosed && !L.IsManaged() && ((bLast && L.Next.IsEmpty()) || (bFirst && L.Prev.IsEmpty())))
	{
		const int32 O = EndNear(L.Control[DragPoint], bLast, 300.f, DragLane);
		if (O != INDEX_NONE && !Net.Lanes[O].IsManaged())
		{
			UndoStack.Last().Add({ O, Net.Lanes[O] });
			const int32 From = bLast ? DragLane : O, To = bLast ? O : DragLane;
			L.Control[DragPoint] = bLast ? Net.Lanes[O].Start() : Net.Lanes[O].End();
			FTrafficNetworkSnapshot::Resample(L);
			Net.Lanes[From].Next.AddUnique(To);
			Net.Lanes[From].bLinksEdited = true;
			Extra = FText::Format(LOCTEXT("Snapped", " Unido a {0}."), FText::FromString(Net.Lanes[O].Name));
		}
	}
	AfterEdit(FText::Format(LOCTEXT("Moved", "Movido {0} m ({1} carriles).{2}"), FText::AsNumber(FMath::RoundToFloat(DragTotal.Size2D() / 10.f) / 10.f), DragWeights.Num(), Extra));
}

void STrafficNetworkPanel::Connect(int32 From, int32 To)
{
	if (!Alive(From) || !Alive(To) || From == To)
	{
		return;
	}
	const FTrafficLaneInfo& A = Net.Lanes[From];
	const FTrafficLaneInfo& B = Net.Lanes[To];
	if (A.Next.Contains(To))
	{
		Status = LOCTEXT("Already", "Ya estaban unidos.");
		return;
	}
	if (A.Kind == ETrafficLaneKind::Approach || A.Kind == ETrafficLaneKind::RoundaboutRing || A.bClosed
		|| B.Kind == ETrafficLaneKind::RoundaboutRing || B.bClosed || (B.Kind == ETrafficLaneKind::Approach && B.Prev.Num() > 0 && Net.Lanes[B.Prev[0]].Kind == ETrafficLaneKind::Approach))
	{
		Status = LOCTEXT("Managed", "Las conexiones de cruces y glorietas no se cambian aquí: las manda su control de paso.");
		return;
	}
	const FVector P0 = A.End(), P1 = B.Start();
	const float Gap = FVector::Dist(P0, P1);
	if (Gap < 60.f)
	{
		PushUndo({ From, To });
		Net.Lanes[From].Next.Add(To);
		Net.Lanes[From].bLinksEdited = true;
		AfterEdit(FText::Format(LOCTEXT("Linked", "{0} sigue por {1}."), FText::FromString(A.Name), FText::FromString(B.Name)));
		return;
	}
	if (Gap > 12000.f)
	{
		Status = FText::Format(LOCTEXT("TooFar", "Están a {0} m: dibuja el carril que los une."), FMath::RoundToInt(Gap / 100.f));
		return;
	}
	// Con hueco: se crea el tramo que los une, saliendo y entrando en la direccion de cada carril.
	const FVector D0 = (A.Points.Last() - A.Points[FMath::Max(0, A.Points.Num() - 2)]).GetSafeNormal();
	const FVector D1 = (B.Points[FMath::Min(1, B.Points.Num() - 1)] - B.Points[0]).GetSafeNormal();
	if (FVector::DotProduct(D0, (P1 - P0).GetSafeNormal()) < -0.2)
	{
		Status = LOCTEXT("Behind", "El segundo carril empieza detrás del final del primero: los coches tendrían que dar la vuelta.");
		return;
	}
	TArray<FVector> C;
	const int32 Steps = FMath::Clamp(FMath::RoundToInt(Gap / 300.f), 3, 60);
	for (int32 i = 0; i <= Steps; ++i)
	{
		FVector P = FMath::CubicInterp(P0, D0 * Gap, P1, D1 * Gap, (double)i / Steps);
		if (i > 0 && i < Steps && bStickToFloor)
		{
			const float Z = FMath::Lerp(P0.Z, P1.Z, (double)i / Steps);
			P.Z = FloorZ(FVector(P.X, P.Y, Z), Z);
		}
		C.Add(P);
	}
	PushUndo({ From, To });
	const int32 New = Net.AddLane(C, FMath::Min(A.LimitKmh, B.LimitKmh));
	{
		FTrafficLaneInfo Before = Net.Lanes[New];
		Before.bDeleted = true;
		UndoStack.Last().Add({ New, Before });
	}
	Net.Lanes[From].Next.Add(New);
	Net.Lanes[From].bLinksEdited = true;
	Net.Lanes[New].Next.Add(To);
	AfterEdit(FText::Format(LOCTEXT("Bridged", "Unidos con un tramo nuevo de {0} m."), FMath::RoundToInt(Net.Lanes[New].LengthCm / 100.f)));
	Select(New, false);
}

void STrafficNetworkPanel::Disconnect(int32 From, int32 To)
{
	if (!Alive(From) || !Alive(To))
	{
		return;
	}
	if (Net.Lanes[From].Kind == ETrafficLaneKind::Approach || Net.Lanes[From].Kind == ETrafficLaneKind::RoundaboutRing || Net.Lanes[To].Kind == ETrafficLaneKind::RoundaboutRing)
	{
		Status = LOCTEXT("Managed2", "Las conexiones de cruces y glorietas no se cambian aquí: las manda su control de paso.");
		return;
	}
	PushUndo({ From });
	Net.Lanes[From].Next.Remove(To);
	Net.Lanes[From].bLinksEdited = true;
	AfterEdit(FText::Format(LOCTEXT("Unlinked", "{0} ya no sigue por {1}."), FText::FromString(Net.Lanes[From].Name), FText::FromString(Net.Lanes[To].Name)));
}

void STrafficNetworkPanel::FinishDrawing()
{
	TArray<FVector> Marks = MoveTemp(Drawing);
	Drawing.Reset();
	if (Marks.Num() < 2)
	{
		Status = LOCTEXT("DrawShort", "Hacen falta al menos dos puntos.");
		return;
	}
	// Curva suave por las marcas, con un punto cada ~4 m pegado al suelo.
	FTrafficLaneInfo Tmp;
	Tmp.Control = Marks;
	FTrafficNetworkSnapshot::Resample(Tmp);
	TArray<FVector> C = Tmp.Points;
	for (int32 i = 1; i + 1 < C.Num(); ++i)
	{
		if (bStickToFloor) { C[i].Z = FloorZ(C[i], C[i].Z); }
	}
	const int32 From = EndNear(C[0], false, 60.f, INDEX_NONE);
	const int32 To = EndNear(C.Last(), true, 60.f, INDEX_NONE);
	TArray<int32> Touched;
	if (From != INDEX_NONE) { Touched.Add(From); }
	PushUndo(Touched);
	const int32 New = Net.AddLane(C, From != INDEX_NONE ? Net.Lanes[From].LimitKmh : 50.f);
	{
		FTrafficLaneInfo Before = Net.Lanes[New];
		Before.bDeleted = true;
		UndoStack.Last().Add({ New, Before });
	}
	FString Joined;
	if (From != INDEX_NONE && !Net.Lanes[From].IsManaged())
	{
		Net.Lanes[From].Next.AddUnique(New);
		Net.Lanes[From].bLinksEdited = true;
		Joined += TEXT(" Viene de ") + Net.Lanes[From].Name + TEXT(".");
	}
	if (To != INDEX_NONE && Net.Lanes[To].Kind != ETrafficLaneKind::RoundaboutRing)
	{
		Net.Lanes[New].Next.AddUnique(To);
		Joined += TEXT(" Sigue por ") + Net.Lanes[To].Name + TEXT(".");
	}
	AfterEdit(FText::FromString(FString::Printf(TEXT("Carril nuevo de %.0f m.%s"), Net.Lanes[New].LengthCm / 100.f, *Joined)));
	Select(New, false);
}

void STrafficNetworkPanel::Erase(int32 InLane)
{
	if (!Alive(InLane))
	{
		return;
	}
	if (Net.Lanes[InLane].IsManaged())
	{
		Status = LOCTEXT("EraseManaged", "Los carriles de cruces y glorietas no se borran aquí: los usa su control de paso.");
		return;
	}
	TArray<int32> Touched = { InLane };
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		if (i != InLane && Alive(i) && Net.Lanes[i].Next.Contains(InLane)) { Touched.Add(i); }
	}
	PushUndo(Touched);
	for (const int32 i : Touched)
	{
		if (i != InLane)
		{
			Net.Lanes[i].Next.Remove(InLane);
			Net.Lanes[i].bLinksEdited = true;
		}
	}
	Net.Lanes[InLane].bDeleted = true;
	AfterEdit(FText::Format(LOCTEXT("Erased", "{0} borrado."), FText::FromString(Net.Lanes[InLane].Name)));
}

void STrafficNetworkPanel::Smooth()
{
	if (!Alive(Selected) || !CanEdit())
	{
		return;
	}
	PushUndo({ Selected });
	FTrafficLaneInfo& L = Net.Lanes[Selected];
	for (int32 Pass = 0; Pass < 4; ++Pass)
	{
		const TArray<FVector> C = L.Control;
		for (int32 i = 1; i + 1 < C.Num(); ++i)
		{
			FVector P = C[i] * 0.5 + (C[i - 1] + C[i + 1]) * 0.25;
			P.Z = C[i].Z;
			L.Control[i] = P;
		}
	}
	L.bEdited = true;
	FTrafficNetworkSnapshot::Resample(L);
	AfterEdit(LOCTEXT("Smoothed", "Suavizado."));
}

// =============================================================================================
// Dibujo en la vista
// =============================================================================================

void STrafficNetworkPanel::RenderTools(const FSceneView* View, FPrimitiveDrawInterface* PDI) const
{
	if (!View || !PDI || PDI->IsHitTesting())
	{
		return;
	}
	const auto Polyline = [PDI](const TArray<FVector>& P, const FLinearColor& C, float Thick)
	{
		for (int32 i = 1; i < P.Num(); ++i)
		{
			PDI->DrawLine(P[i - 1] + Up, P[i] + Up, C, SDPG_Foreground, Thick, 0.f, true);
		}
	};
	if (Alive(Selected))
	{
		const FTrafficLaneInfo& L = Net.Lanes[Selected];
		for (const int32 P : L.Prev) { Polyline(Net.Lanes[P].Points, FLinearColor(0.15f, 0.4f, 1.f), 4.f); }
		for (const int32 N : L.Next) { Polyline(Net.Lanes[N].Points, FLinearColor(0.1f, 1.f, 0.3f), 4.f); }
		Polyline(L.Points, FLinearColor::White, 6.f);
	}
	if (bDragging)
	{
		for (const TPair<int32, TArray<float>>& W : DragWeights)
		{
			Polyline(Net.Lanes[W.Key].Points, FLinearColor(1.f, 0.75f, 0.1f), 6.f);
		}
		PDI->DrawPoint(Net.Lanes[DragLane].Control[DragPoint] + Up, FLinearColor(1.f, 0.4f, 0.05f), 18.f, SDPG_Foreground);
		return;
	}
	// Lo que se movera si se arrastra desde aqui.
	for (const TPair<int32, TArray<float>>& W : HoverWeights)
	{
		if (!Alive(W.Key)) { continue; }
		const TArray<FVector>& C = Net.Lanes[W.Key].Control;
		for (int32 i = 1; i < C.Num() && i < W.Value.Num(); ++i)
		{
			const float T = FMath::Max(W.Value[i - 1], W.Value[i]);
			if (T > 0.02f)
			{
				PDI->DrawLine(C[i - 1] + Up, C[i] + Up, FMath::Lerp(FLinearColor(1.f, 0.9f, 0.3f), FLinearColor(1.f, 0.35f, 0.05f), T), SDPG_Foreground, 3.f + 5.f * T, 0.f, true);
			}
		}
	}
	if (Alive(HoverLane))
	{
		if (Tool != ETrafficTool::Move)
		{
			Polyline(Net.Lanes[HoverLane].Points, Tool == ETrafficTool::Erase ? FLinearColor(1.f, 0.1f, 0.1f) : FLinearColor(1.f, 0.9f, 0.3f), 5.f);
		}
		PDI->DrawPoint(HoverPoint + Up, FLinearColor(1.f, 0.5f, 0.1f), 16.f, SDPG_Foreground);
	}
	if (Tool == ETrafficTool::Connect || Tool == ETrafficTool::Draw)
	{
		const FVector Eye = View->ViewLocation;
		for (int32 i = 0; i < Net.Lanes.Num(); ++i)
		{
			const FTrafficLaneInfo& L = Net.Lanes[i];
			if (L.bDeleted || L.bClosed || FVector::DistSquared(L.Start(), Eye) > FMath::Square(80000.0) && FVector::DistSquared(L.End(), Eye) > FMath::Square(80000.0))
			{
				continue;
			}
			PDI->DrawPoint(L.Start() + Up, FLinearColor(0.2f, 0.55f, 1.f), 10.f, SDPG_Foreground);
			PDI->DrawPoint(L.End() + Up, FLinearColor(0.15f, 1.f, 0.35f), 10.f, SDPG_Foreground);
			if (Tool == ETrafficTool::Connect)
			{
				for (const int32 N : L.Next)
				{
					const bool bHot = i == HoverFrom && N == HoverTo;
					PDI->DrawPoint(LinkMark(i, N) + Up * 2.f, bHot ? FLinearColor(1.f, 0.1f, 0.1f) : FLinearColor::White, bHot ? 18.f : 11.f, SDPG_Foreground);
				}
			}
		}
	}
	if (Alive(ConnectFrom))
	{
		const FVector To = Alive(HoverLane) && HoverLane != ConnectFrom ? Net.Lanes[HoverLane].Start() : (bCursorOnGround ? CursorGround : Net.Lanes[ConnectFrom].End());
		PDI->DrawLine(Net.Lanes[ConnectFrom].End() + Up * 2.f, To + Up * 2.f, FLinearColor(0.15f, 1.f, 0.35f), SDPG_Foreground, 6.f, 0.f, true);
	}
	if (Tool == ETrafficTool::Draw)
	{
		FTrafficLaneInfo Tmp;
		Tmp.Control = Drawing;
		if (bCursorOnGround)
		{
			const int32 Near = EndNear(CursorGround, Drawing.Num() > 0, 400.f, INDEX_NONE);
			const FVector P = Near == INDEX_NONE ? CursorGround : (Drawing.Num() > 0 ? Net.Lanes[Near].Start() : Net.Lanes[Near].End());
			Tmp.Control.Add(P);
			PDI->DrawPoint(P + Up, Near == INDEX_NONE ? FLinearColor(1.f, 0.5f, 0.1f) : FLinearColor(0.1f, 1.f, 0.3f), Near == INDEX_NONE ? 14.f : 22.f, SDPG_Foreground);
		}
		FTrafficNetworkSnapshot::Resample(Tmp);
		Polyline(Tmp.Points, FLinearColor(1.f, 0.75f, 0.1f), 5.f);
		for (const FVector& P : Drawing) { PDI->DrawPoint(P + Up, FLinearColor(1.f, 0.85f, 0.2f), 12.f, SDPG_Foreground); }
	}
}

void STrafficNetworkPanel::GetLabels(TArray<TTuple<FVector, FString, FLinearColor>>& Out) const
{
	if (Alive(Selected))
	{
		const FTrafficLaneInfo& L = Net.Lanes[Selected];
		Out.Emplace(L.Mid(), FString::Printf(TEXT("%s  %.0f km/h"), *L.Name, L.LimitKmh), FLinearColor::White);
		for (const int32 N : L.Next) { Out.Emplace(Net.Lanes[N].Mid(), TEXT("sigue: ") + Net.Lanes[N].Name, FLinearColor(0.4f, 1.f, 0.5f)); }
		for (const int32 P : L.Prev) { Out.Emplace(Net.Lanes[P].Mid(), TEXT("viene: ") + Net.Lanes[P].Name, FLinearColor(0.5f, 0.7f, 1.f)); }
	}
	if (Alive(HoverLane) && HoverLane != Selected && !bDragging)
	{
		Out.Emplace(HoverPoint, Net.Lanes[HoverLane].Name, FLinearColor(1.f, 0.9f, 0.4f));
	}
	if (Alive(HoverFrom) && Alive(HoverTo))
	{
		Out.Emplace(LinkMark(HoverFrom, HoverTo), FString::Printf(TEXT("clic: quitar %s -> %s"), *Net.Lanes[HoverFrom].Name, *Net.Lanes[HoverTo].Name), FLinearColor(1.f, 0.5f, 0.4f));
	}
}

// =============================================================================================
// Pruebas por consola
// =============================================================================================

FString STrafficNetworkPanel::TestCommand(const TArray<FString>& A)
{
	const auto Find = [this](const FString& Name) { return Net.Lanes.IndexOfByPredicate([&Name](const FTrafficLaneInfo& L) { return L.Name == Name && !L.bDeleted; }); };
	const auto State = [this] { return FString::Printf(TEXT(" | %d carriles, %d conexiones, %d con fallos, sin guardar=%d, deshacer=%d | %s"), Net.NumLanes, Net.NumLinks, Net.NumFaulty, Net.HasUnsaved() ? 1 : 0, UndoStack.Num(), *Status.ToString()); };
	if (A.IsEmpty()) { return State(); }
	if (A[0] == TEXT("mover") && A.Num() >= 4)
	{
		const int32 L = Find(A[1]);
		if (L == INDEX_NONE) { return TEXT("no existe"); }
		Select(L, true);
		const int32 P = A.Num() > 4 ? FMath::Clamp(FCString::Atoi(*A[4]), 0, Net.Lanes[L].Control.Num() - 1) : Net.Lanes[L].Control.Num() / 2;
		const FVector Before = Net.Lanes[L].Control[P];
		MoveBegin(L, P);
		const int32 N = DragWeights.Num();
		MoveTo(FVector(FCString::Atof(*A[2]), FCString::Atof(*A[3]), 0.f));
		MoveEnd();
		return FString::Printf(TEXT("punto %d de %d movido %s, %d carriles"), P, Net.Lanes[L].Control.Num(), *(Net.Lanes[L].Control[P] - Before).ToCompactString(), N) + State();
	}
	if (A[0] == TEXT("conectar") && A.Num() >= 3) { Connect(Find(A[1]), Find(A[2])); return State(); }
	if (A[0] == TEXT("quitar") && A.Num() >= 3) { Disconnect(Find(A[1]), Find(A[2])); return State(); }
	if (A[0] == TEXT("borrar") && A.Num() >= 2) { Erase(Find(A[1])); return State(); }
	if (A[0] == TEXT("dibujar") && A.Num() >= 7)
	{
		for (int32 i = 1; i + 2 < A.Num(); i += 3) { Drawing.Add(FVector(FCString::Atof(*A[i]), FCString::Atof(*A[i + 1]), FCString::Atof(*A[i + 2]))); }
		FinishDrawing();
		return State();
	}
	if (A[0] == TEXT("herramienta") && A.Num() >= 2) { SetTool((ETrafficTool)FMath::Clamp(FCString::Atoi(*A[1]), 0, 3)); return State(); }
	if (A[0] == TEXT("deshacer")) { Undo(); return State(); }
	if (A[0] == TEXT("guardar")) { SaveEdits(); return State(); }
	if (A[0] == TEXT("leer")) { Reload(); return State(); }
	if (A[0] == TEXT("arriba")) { ViewFromAbove(); return State(); }
	if (A[0] == TEXT("ver") && A.Num() >= 2) { Select(Find(A[1]), true); return Details().ToString() + State(); }
	return TEXT("orden desconocida");
}

#undef LOCTEXT_NAMESPACE
