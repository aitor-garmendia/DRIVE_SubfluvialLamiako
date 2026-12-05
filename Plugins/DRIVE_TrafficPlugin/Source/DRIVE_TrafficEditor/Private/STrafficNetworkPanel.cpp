#include "STrafficNetworkPanel.h"
#include "TrafficEditorSettings.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/TrafficViewSubsystem.h"
#include "Components/LineBatchComponent.h"
#include "Components/TrafficIntersectionController.h"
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
#include "Widgets/Images/SImage.h"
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

	FLinearColor KindColor(ETrafficLaneKind K)
	{
		switch (K)
		{
		case ETrafficLaneKind::Merge: return FLinearColor(0.8f, 0.1f, 0.9f);
		case ETrafficLaneKind::Approach: return FLinearColor(1.f, 0.55f, 0.05f);
		case ETrafficLaneKind::RoundaboutRing: return FLinearColor(1.f, 0.9f, 0.05f);
		case ETrafficLaneKind::RoundaboutLink: return FLinearColor(0.75f, 0.8f, 0.1f);
		case ETrafficLaneKind::OpenEnd: return FLinearColor(0.5f, 0.5f, 0.5f);
		default: return FLinearColor(0.05f, 0.45f, 1.f);
		}
	}

	TSharedRef<SWidget> Legend(ETrafficLaneKind K, const FText& Text)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0.f, 0.f, 8.f, 0.f)
			[
				SNew(SBox).WidthOverride(22.f).HeightOverride(8.f)
				[ SNew(SImage).Image(FAppStyle::GetBrush("WhiteBrush")).ColorAndOpacity(KindColor(K)) ]
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center) [ SNew(STextBlock).AutoWrapText(true).Text(Text) ];
	}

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
			+ SUniformGridPanel::Slot(0, 0) [ ToolButton(ETrafficTool::Edit, LOCTEXT("TEdit", "Editar curva"), LOCTEXT("TEditTip", "Puntos y tiradores del carril, como en un editor de curvas")) ]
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
			SNew(SVerticalBox).Visibility_Lambda([this] { return Tool == ETrafficTool::Edit && Alive(Selected) ? EVisibility::Visible : EVisibility::Collapsed; })
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SWrapBox).UseAllottedSize(true).InnerSlotPadding(FVector2D(6.f, 4.f))
				+ SWrapBox::Slot()
				[
					SNew(SButton).Text(LOCTEXT("SmoothPt", "Alisar punto")).ToolTipText(LOCTEXT("SmoothPtTip", "Coloca los tiradores del punto para que la curva pase suave"))
					.IsEnabled_Lambda([this] { return ActiveAnchor != INDEX_NONE; })
					.OnClicked_Lambda([this] { SmoothPoint(); return FReply::Handled(); })
				]
				+ SWrapBox::Slot()
				[
					SNew(SButton).Text(LOCTEXT("RemovePt", "Quitar punto")).ToolTipText(LOCTEXT("RemovePtTip", "Tecla Supr"))
					.IsEnabled_Lambda([this] { return ActiveAnchor != INDEX_NONE; })
					.OnClicked_Lambda([this] { RemovePoint(); return FReply::Handled(); })
				]
				+ SWrapBox::Slot()
				[
					SNew(SButton).Text(LOCTEXT("Fewer", "Menos puntos")).ToolTipText(LOCTEXT("FewerTip", "Describe el carril entero con menos puntos"))
					.OnClicked_Lambda([this] { Refit(2.f); return FReply::Handled(); })
				]
				+ SWrapBox::Slot()
				[
					SNew(SButton).Text(LOCTEXT("MorePts", "Más puntos"))
					.OnClicked_Lambda([this] { Refit(0.5f); return FReply::Handled(); })
				]
			]
			+ SVerticalBox::Slot().AutoHeight().Padding(2.f, 4.f)
			[ Check(LOCTEXT("NeighMove", "Cambiar también los carriles de al lado"), LOCTEXT("NeighTip", "Se desplazan lo mismo que este"), &bMoveNeighbours) ]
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
					+ SWrapBox::Slot().VAlign(VAlign_Center)
					[
						SNew(SCheckBox)
						.ToolTipText(LOCTEXT("NoPhysTip", "Los coches van sin física (modo simple) por este carril y al acercarse a él. Para tramos con escalones del firme en los que se atascan o vuelcan: siguen el carril y la altura del suelo."))
						.IsChecked_Lambda([this] { return Alive(Selected) && Net.Lanes[Selected].bNoPhysics ? ECheckBoxState::Checked : ECheckBoxState::Unchecked; })
						.OnCheckStateChanged_Lambda([this](ECheckBoxState S) { SetNoPhysics(Selected, S == ECheckBoxState::Checked); })
						[ SNew(STextBlock).Text(LOCTEXT("NoPhys", "Sin física")) ]
					]
					+ SWrapBox::Slot().VAlign(VAlign_Center) [ SNew(STextBlock).Text(LOCTEXT("EndLabel", "Al final:")) ]
					+ SWrapBox::Slot()
					[
						SNew(SSegmentedControl<EEnd>)
						.Value_Lambda([this] { return EndOf(Selected); })
						.OnValueChanged_Lambda([this](EEnd V) { SetEnd(V); })
						+ SSegmentedControl<EEnd>::Slot(EEnd::Continue).Text(LOCTEXT("EndCont", "Sigue")).ToolTip(LOCTEXT("EndContTip", "Sigue por los carriles con los que está conectado"))
						+ SSegmentedControl<EEnd>::Slot(EEnd::Merge).Text(LOCTEXT("EndMerge", "Se incorpora")).ToolTip(LOCTEXT("EndMergeTip", "El carril se acaba: los coches tienen que meterse en el de al lado"))
						+ SSegmentedControl<EEnd>::Slot(EEnd::Out).Text(LOCTEXT("EndOut", "Acaba la red")).ToolTip(LOCTEXT("EndOutTip", "Los coches desaparecen al llegar al final"))
					]
					+ SWrapBox::Slot()
					[
						SNew(SButton).Text(LOCTEXT("NoJunction", "Quitar cruce")).ToolTipText(LOCTEXT("NoJunctionTip", "Los carriles de este cruce pasan a normales: los coches siguen sin ceder el paso"))
						.Visibility_Lambda([this] { return Alive(Selected) && (Net.Lanes[Selected].bIntersectionEntry || Net.Lanes[Selected].bIntersectionExit) ? EVisibility::Visible : EVisibility::Collapsed; })
						.OnClicked_Lambda([this] { RemoveJunction(); return FReply::Handled(); })
					]
					+ SWrapBox::Slot() [ SNew(SButton).Text(LOCTEXT("Focus", "Ir al carril")).OnClicked_Lambda([this] { FocusLane(Selected); return FReply::Handled(); }) ]
				]
			]
		]
		// ---- Colores ----
		+ SVerticalBox::Slot().AutoHeight().Padding(6.f, 2.f)
		[
			SNew(SExpandableArea).AreaTitle(LOCTEXT("LegendTitle", "Qué significa cada color"))
			.Visibility_Lambda([this] { return Mode == EColorMode::Kind ? EVisibility::Visible : EVisibility::Collapsed; })
			.BodyContent()
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::Normal, LOCTEXT("LgNormal", "Carril normal")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::Approach, LOCTEXT("LgCross", "Cruce: se llega a él y se elige por dónde seguir, cediendo el paso")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::Merge, LOCTEXT("LgMerge", "Incorporación: el carril se acaba y hay que meterse en el de al lado")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::RoundaboutRing, LOCTEXT("LgRing", "Anillo de glorieta")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::RoundaboutLink, LOCTEXT("LgLink", "Entrada o salida de glorieta")) ]
				+ SVerticalBox::Slot().AutoHeight().Padding(4.f, 2.f) [ Legend(ETrafficLaneKind::OpenEnd, LOCTEXT("LgOut", "Final de la red: los coches desaparecen")) ]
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
			: LOCTEXT("HConnect", "Arrastra de un carril al siguiente. Desde mitad de un carril que sigue: desvío. Clic en una marca blanca: quitar esa conexión.");
	case ETrafficTool::Draw:
		return Drawing.Num() ? LOCTEXT("HDraw2", "Sigue marcando. Intro: terminar. Retroceso: quitar el último. Esc: cancelar.")
			: LOCTEXT("HDraw", "Marca el carril clic a clic. Si empiezas o acabas junto a otro, se unen.");
	case ETrafficTool::Erase: return LOCTEXT("HErase", "Clic en el carril que sobra.");
	default:
		return Alive(Selected) ? LOCTEXT("HEdit2", "Arrastra puntos y tiradores. Doble clic en la curva: añadir punto. Supr: quitarlo. Mayús con un tirador: quiebro.")
			: LOCTEXT("HEdit", "Haz clic en un carril para ver los puntos de su curva.");
	}
}

void STrafficNetworkPanel::SetTool(ETrafficTool InTool)
{
	Tool = InTool;
	ActiveAnchor = INDEX_NONE;
	if (Tool == ETrafficTool::Edit && Alive(Selected)) { EnsureCurve(Selected); }
	Drawing.Reset();
	ConnectFrom = INDEX_NONE;
	HoverPart = EPart::None;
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
	Selected = HoverLane = ActiveAnchor = INDEX_NONE;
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
	return KindColor(L.Kind);
}

FVector STrafficNetworkPanel::LinkMark(int32 From, int32 To) const
{
	// Un poco dentro del carril siguiente: asi las salidas de una bifurcacion no caen todas en el mismo punto.
	const FTrafficLaneInfo& B = Net.Lanes[To];
	if (B.Points.Num() < 2)
	{
		return B.Start();
	}
	if (Net.Lanes[From].MergeTarget == To)
	{
		return FMath::Lerp(Net.Lanes[From].End(), Net.NearestOnLane(To, Net.Lanes[From].End()), 0.5);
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
	if (Selected != InLane)
	{
		ActiveAnchor = INDEX_NONE;
		FitTolerance = 25.f;
	}
	Selected = InLane;
	if (Tool == ETrafficTool::Edit)
	{
		EnsureCurve(InLane);
	}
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
	if (L.bNoPhysics) { T += TEXT("\nSin f\u00edsica: los coches van en modo simple"); }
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
		const auto Try = [&](int32 From, int32 To)
		{
			const FVector D = LinkMark(From, To) + Up * 2.f - Origin;
			const double Len = D.Size();
			const double Cos = Len > 100.0 ? FVector::DotProduct(D / Len, Direction) : -1.0;
			if (Cos > BestCos)
			{
				BestCos = Cos;
				OutFrom = From;
				OutTo = To;
			}
		};
		for (const int32 N : Net.Lanes[i].Next)
		{
			if (!Net.Lanes[i].IsRing()) { Try(i, N); }
		}
		if (Alive(Net.Lanes[i].RingOut)) { Try(Net.Lanes[i].RingOut, i); }
		if (Alive(Net.Lanes[i].MergeTarget)) { Try(i, Net.Lanes[i].MergeTarget); }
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

STrafficNetworkPanel::EPart STrafficNetworkPanel::PartUnder(const FVector& Origin, const FVector& Direction, int32& OutAnchor) const
{
	OutAnchor = INDEX_NONE;
	if (Tool != ETrafficTool::Edit || !Alive(Selected))
	{
		return EPart::None;
	}
	const TArray<FTrafficAnchor>& A = Net.Lanes[Selected].Anchors;
	EPart Best = EPart::None;
	double BestCos = FMath::Cos(FMath::DegreesToRadians(0.9));
	const auto Try = [&](const FVector& P, EPart Part, int32 i)
	{
		const FVector D = P + Up - Origin;
		const double Len = D.Size();
		const double Cos = Len > 50.0 ? FVector::DotProduct(D / Len, Direction) : -1.0;
		if (Cos > BestCos)
		{
			BestCos = Cos;
			Best = Part;
			OutAnchor = i;
		}
	};
	// Los tiradores solo se ven en el punto activo, y mandan si estan mas cerca del raton.
	if (A.IsValidIndex(ActiveAnchor))
	{
		if (ActiveAnchor > 0) { Try(A[ActiveAnchor].P + A[ActiveAnchor].In, EPart::In, ActiveAnchor); }
		if (ActiveAnchor + 1 < A.Num()) { Try(A[ActiveAnchor].P + A[ActiveAnchor].Out, EPart::Out, ActiveAnchor); }
	}
	for (int32 i = 0; i < A.Num(); ++i) { Try(A[i].P, EPart::Anchor, i); }
	return Best;
}

void STrafficNetworkPanel::Hover(const FVector& Origin, const FVector& Direction)
{
	if (bDragging)
	{
		return;
	}
	HoverLane = LaneUnder(Origin, Direction, HoverPoint);
	HoverPart = EPart::None;
	HoverFrom = HoverTo = INDEX_NONE;
	HoverPart = PartUnder(Origin, Direction, HoverAnchor);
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
	// Red leida durante una partida que ya acabo: los cambios irian a un mundo que ya no existe y "Guardar" no guardaba
	// nada (2026-12-05: un carril borrado tres veces volvia a salir). Se vuelve a leer antes del primer cambio. Durante
	// la partida no se puede editar, asi que lo normal es que no haya nada que perder.
	if (Net.IsStale())
	{
		const bool bLost = Net.HasUnsaved();
		Net = FTrafficNetworkSnapshot();   // sin cambios: Reload no pregunta por guardarlos (no se podria)
		Reload();
		if (bLost)
		{
			Status = LOCTEXT("Stale", "Esos cambios se hicieron sobre la red de la partida, que ya se cerró, y no se podían guardar. Se ha vuelto a leer la red: repítelos.");
			return false;
		}
	}
	return true;
}

bool STrafficNetworkPanel::Press(const FVector& Origin, const FVector& Direction, bool bDoubleClick, bool bCtrl)
{
	bDragging = false;
	Hover(Origin, Direction);
	if (HoverLane != INDEX_NONE && Tool != ETrafficTool::Draw && Tool != ETrafficTool::Edit)
	{
		Select(HoverLane, false);
	}
	if (Tool != ETrafficTool::Edit && !CanEdit())
	{
		return true;
	}
	switch (Tool)
	{
	case ETrafficTool::Edit:
		if (HoverPart != EPart::None && !bDoubleClick)
		{
			const FTrafficAnchor& A = Net.Lanes[Selected].Anchors[HoverAnchor];
			ActiveAnchor = HoverAnchor;
			if (CanEdit())
			{
				BeginPart(Selected, HoverAnchor, HoverPart, HoverPart == EPart::Anchor ? A.P : (HoverPart == EPart::In ? A.P + A.In : A.P + A.Out));
			}
		}
		else if (HoverPart == EPart::None && HoverLane != INDEX_NONE)
		{
			if (HoverLane == Selected && (bDoubleClick || bCtrl) && CanEdit())
			{
				int32 Seg = 0;
				double T = 0.0;
				TrafficCurve::Closest(Net.Lanes[Selected].Anchors, HoverPoint, Seg, T);
				InsertPoint(Selected, Seg, T);
			}
			else if (HoverLane != Selected)
			{
				if (Net.Lanes[HoverLane].IsRing()) { Status = LOCTEXT("RingFixed", "El anillo de la glorieta no se mueve: mueve sus entradas y salidas."); }
				Select(HoverLane, false);
			}
			else
			{
				ActiveAnchor = INDEX_NONE;
			}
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
			ConnectPoint = HoverPoint;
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
			FVector P = Near == INDEX_NONE ? CursorGround : (Drawing.Num() > 0 ? Net.Lanes[Near].Start() : Net.Lanes[Near].End());
			if (Near == INDEX_NONE) { RingNear(CursorGround, 250.f, P); }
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

void STrafficNetworkPanel::Drag(const FVector& Origin, const FVector& Direction, bool bShift)
{
	if (bDragging)
	{
		// Sobre el plano horizontal del punto cogido; cerca del horizonte no se deja que salte.
		if (Direction.Z < -0.02 && Origin.Z > DragGrab.Z)
		{
			const FVector P = Origin + Direction * ((DragGrab.Z - Origin.Z) / Direction.Z);
			MovePart((P - DragGrab).GetClampedToMaxSize(30000.0), bShift);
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
		EndPart();
	}
	if (Tool == ETrafficTool::Connect && ConnectFrom != INDEX_NONE)
	{
		const int32 From = ConnectFrom;
		ConnectFrom = INDEX_NONE;
		HoverLane = LaneUnder(Origin, Direction, HoverPoint);
		if (HoverLane != INDEX_NONE && HoverLane != From)
		{
			if (IsDiverge(From, ConnectPoint, HoverLane, HoverPoint)) { Diverge(From, ConnectPoint, HoverLane, HoverPoint); }
			else { Connect(From, HoverLane, Net.Lanes[From].IsRing() ? ConnectPoint : HoverPoint); }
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
	if (InKey == EKeys::Escape)
	{
		if (Drawing.Num()) { Drawing.Reset(); }
		else if (bDragging) { MovePart(FVector::ZeroVector, false); EndPart(); }
		else if (ActiveAnchor != INDEX_NONE) { ActiveAnchor = INDEX_NONE; }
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
	if ((InKey == EKeys::Delete || InKey == EKeys::BackSpace) && Tool == ETrafficTool::Edit && ActiveAnchor != INDEX_NONE && CanEdit())
	{
		RemovePoint();
		return true;
	}
	if (InKey == EKeys::Delete)
	{
		// Que Supr no borre una pieza del mapa por error.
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
				Net.Lanes[U.Lane].MarkAll();
			}
		}
	}
	AfterEdit(LOCTEXT("Undone", "Deshecho."));
}

void STrafficNetworkPanel::AfterEdit(const FText& Message)
{
	Net.Recheck();
	if (!Alive(Selected)) { Selected = ActiveAnchor = INDEX_NONE; }
	else if (Tool == ETrafficTool::Edit) { EnsureCurve(Selected); }
	if (Alive(Selected) && !Net.Lanes[Selected].Anchors.IsValidIndex(ActiveAnchor)) { ActiveAnchor = INDEX_NONE; }
	if (!Alive(HoverLane)) { HoverLane = INDEX_NONE; }
	HoverPart = EPart::None;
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

bool STrafficNetworkPanel::EnsureCurve(int32 Lane)
{
	if (!Alive(Lane) || Net.Lanes[Lane].bClosed || Net.Lanes[Lane].Control.Num() < 2)
	{
		return false;
	}
	FTrafficLaneInfo& L = Net.Lanes[Lane];
	if (L.Anchors.IsEmpty())
	{
		TrafficCurve::Fit(L.Control, 25.f, L.Anchors, L.Inner);
	}
	return L.Anchors.Num() >= 2;
}

float STrafficNetworkPanel::HeightOver(int32 Lane) const
{
	if (!bStickToFloor)
	{
		return 0.f;
	}
	// Mediana de la altura del carril sobre su suelo.
	const TArray<FVector>& C = Net.Lanes[Lane].Control;
	TArray<float> H;
	const int32 Step = FMath::Max(1, C.Num() / 25);
	for (int32 i = 0; i < C.Num(); i += Step) { H.Add(C[i].Z - FloorZ(C[i], C[i].Z)); }
	H.Sort();
	return H.Num() ? FMath::Clamp(H[H.Num() / 2], -40.f, 40.f) : 0.f;
}

void STrafficNetworkPanel::RefreshSegment(int32 Lane, int32 Seg)
{
	FTrafficLaneInfo& L = Net.Lanes[Lane];
	if (!L.Inner.IsValidIndex(Seg) || !L.Anchors.IsValidIndex(Seg + 1))
	{
		return;
	}
	TrafficCurve::Sample(L.Anchors[Seg], L.Anchors[Seg + 1], 400.f, L.Inner[Seg]);
	if (bStickToFloor)
	{
		// La altura la ponen los extremos y el suelo: la que traia el tramo no vale al cambiar de sitio.
		const float Z0 = L.Anchors[Seg].P.Z, Z1 = L.Anchors[Seg + 1].P.Z;
		const float Over = HeightOver(Lane);
		const int32 N = L.Inner[Seg].Num();
		for (int32 i = 0; i < N; ++i)
		{
			FVector& P = L.Inner[Seg][i];
			const float Z = FMath::Lerp(Z0, Z1, (i + 1.f) / (N + 1.f));
			const float F = FloorZ(FVector(P.X, P.Y, Z), BIG_NUMBER);
			P.Z = F < BIG_NUMBER * 0.5f ? F + Over : Z;
		}
	}
}

void STrafficNetworkPanel::RebuildLane(int32 Lane)
{
	FTrafficLaneInfo& L = Net.Lanes[Lane];
	TrafficCurve::Flatten(L.Anchors, L.Inner, L.Control);
	FTrafficNetworkSnapshot::Resample(L);
	L.bEdited = true;
}

void STrafficNetworkPanel::TouchAnchor(int32 Lane, int32 Anchor)
{
	RefreshSegment(Lane, Anchor - 1);
	RefreshSegment(Lane, Anchor);
}

void STrafficNetworkPanel::Joined(int32 Lane, bool bEnd, TArray<TPair<int32, bool>>& Out) const
{
	Out.Reset();
	const FTrafficLaneInfo& L = Net.Lanes[Lane];
	const FVector P = bEnd ? L.End() : L.Start();
	TArray<int32> Near = bEnd ? L.Next : L.Prev;
	// Los que salen del mismo punto (bifurcacion) o llegan a el (incorporacion) tambien.
	for (const int32 N : bEnd ? L.Next : L.Prev) { Near.Append(bEnd ? Net.Lanes[N].Prev : Net.Lanes[N].Next); }
	for (const int32 O : Near)
	{
		if (!Alive(O) || O == Lane || Net.Lanes[O].bClosed) { continue; }
		const bool bStart = FVector::Dist(Net.Lanes[O].Start(), P) < 60.f;
		if (bStart || FVector::Dist(Net.Lanes[O].End(), P) < 60.f) { Out.AddUnique(TPair<int32, bool>(O, bStart)); }
	}
}

void STrafficNetworkPanel::Neighbours(int32 Lane, const FVector& Near, TArray<int32>& Out) const
{
	for (int32 Side = 0; Side < 2; ++Side)
	{
		int32 L = Lane;
		for (int32 Guard = 0; Guard < 6; ++Guard)
		{
			L = Side == 0 ? Net.Lanes[L].Left : Net.Lanes[L].Right;
			if (!Alive(L) || L == Lane || Out.Contains(L) || Net.Lanes[L].bClosed) { break; }
			if (FVector::Dist2D(Net.NearestOnLane(L, Near), Near) > 2000.f) { break; }
			Out.Add(L);
		}
	}
}

void STrafficNetworkPanel::ShiftEnd(int32 Lane, bool bStart, const FVector& Delta, float Reach)
{
	FTrafficLaneInfo& L = Net.Lanes[Lane];
	const TArray<FVector> Old = L.Control;
	const int32 N = Old.Num();
	Reach = FMath::Max(1.f, FMath::Min(Reach, L.LengthCm));
	float D = 0.f;
	for (int32 k = 0; k < N; ++k)
	{
		const int32 i = bStart ? k : N - 1 - k;
		if (k > 0) { D += FVector::Dist(Old[i], Old[bStart ? i - 1 : i + 1]); }
		if (D >= Reach && k > 0) { break; }
		L.Control[i] = Old[i] + Delta * FMath::Square(FMath::Cos(FMath::Min(D / Reach, 1.f) * HALF_PI));
	}
	L.DropCurve();
	L.bEdited = true;
	FTrafficNetworkSnapshot::Resample(L);
}

void STrafficNetworkPanel::BeginPart(int32 Lane, int32 Anchor, EPart Part, const FVector& Grab)
{
	if (!EnsureCurve(Lane))
	{
		return;
	}
	TArray<int32> Touched = { Lane };
	TArray<TPair<int32, bool>> Ends;
	const int32 Last = Net.Lanes[Lane].Anchors.Num() - 1;
	if (Anchor == 0 || Anchor == Last)
	{
		Joined(Lane, Anchor == Last, Ends);
		for (const TPair<int32, bool>& J : Ends)
		{
			EnsureCurve(J.Key);
			Touched.AddUnique(J.Key);
		}
	}
	if (bMoveNeighbours)
	{
		TArray<int32> Side;
		Neighbours(Lane, Grab, Side);
		for (const int32 O : Side)
		{
			Touched.AddUnique(O);
			for (const bool bEnd : { false, true })
			{
				Joined(O, bEnd, Ends);
				for (const TPair<int32, bool>& J : Ends) { Touched.AddUnique(J.Key); }
			}
		}
	}
	bDragging = true;
	DragLane = Lane;
	DragAnchor = Anchor;
	DragPart = Part;
	DragGrab = Grab;
	DragTotal = FVector::ZeroVector;
	PushUndo(Touched);
}

void STrafficNetworkPanel::MovePart(const FVector& Total, bool bShift)
{
	if (!bDragging || UndoStack.IsEmpty())
	{
		return;
	}
	DragTotal = Total;
	// Siempre desde como estaba al empezar.
	for (const FUndo& U : UndoStack.Last())
	{
		Net.Lanes[U.Lane] = U.Info;
	}
	if (Total.Size() < 1.0)
	{
		return;
	}
	FTrafficLaneInfo& L = Net.Lanes[DragLane];
	const FTrafficLaneInfo Before = L;
	const int32 Last = L.Anchors.Num() - 1;
	const bool bEnd = DragAnchor == Last, bStart = DragAnchor == 0;
	FTrafficAnchor& A = L.Anchors[DragAnchor];
	if (DragPart == EPart::Anchor)
	{
		FVector P = A.P + Total;
		if (bStickToFloor) { P.Z = FloorZ(FVector(P.X, P.Y, A.P.Z), A.P.Z) + HeightOver(DragLane); }
		// Punta sujeta a una glorieta: no se suelta, resbala por el anillo.
		const int32 Pin = bEnd ? L.RingIn : (bStart ? L.RingOut : INDEX_NONE);
		if (Alive(Pin))
		{
			// Y sale o entra siempre en la direccion de la marcha en ese punto del anillo.
			float S = 0.f;
			FVector Q, Dir;
			P = Net.NearestOnLane(Pin, P, &S);
			Net.AtDistance(Pin, S, Q, Dir);
			A.Out = Dir * A.Out.Size();
			A.In = -Dir * A.In.Size();
		}
		const FVector Delta = P - A.P;
		A.P = P;
		if (bStart || bEnd)
		{
			TArray<TPair<int32, bool>> Ends;
			// Con las posiciones de antes: los que compartian el punto.
			Net.Lanes[DragLane].Control = Before.Control;
			Joined(DragLane, bEnd, Ends);
			for (const TPair<int32, bool>& J : Ends)
			{
				FTrafficLaneInfo& O = Net.Lanes[J.Key];
				if (O.Anchors.Num() < 2) { continue; }
				const int32 i = J.Value ? 0 : O.Anchors.Num() - 1;
				O.Anchors[i].P = P;
				TouchAnchor(J.Key, i);
				RebuildLane(J.Key);
			}
		}
	}
	else
	{
		FVector& H = DragPart == EPart::In ? A.In : A.Out;
		FVector& Other = DragPart == EPart::In ? A.Out : A.In;
		H += FVector(Total.X, Total.Y, 0.0);
		if (bShift) { A.bCorner = true; }
		if (!A.bCorner && !H.IsNearlyZero())
		{
			Other = -H.GetSafeNormal() * Other.Size();
		}
		if ((bStart || bEnd) && !A.bCorner)
		{
			// La direccion se transmite al carril unido, para que no haya quiebro en la junta.
			TArray<TPair<int32, bool>> Ends;
			Joined(DragLane, bEnd, Ends);
			const FVector Dir = (bEnd ? -A.In : A.Out).GetSafeNormal();
			for (const TPair<int32, bool>& J : Ends)
			{
				FTrafficLaneInfo& O = Net.Lanes[J.Key];
				if (O.Anchors.Num() < 2) { continue; }
				const int32 i = J.Value ? 0 : O.Anchors.Num() - 1;
				FTrafficAnchor& X = O.Anchors[i];
				const FVector Was = (J.Value ? X.Out : -X.In).GetSafeNormal();
				// Solo si ya iban mas o menos en la misma direccion (no en un cruce).
				if (FVector::DotProduct(Was, (bEnd ? -Before.Anchors.Last().In : Before.Anchors[0].Out).GetSafeNormal()) < 0.8) { continue; }
				X.Out = Dir * X.Out.Size();
				X.In = -Dir * X.In.Size();
				TouchAnchor(J.Key, i);
				RebuildLane(J.Key);
			}
		}
	}
	TouchAnchor(DragLane, DragAnchor);
	RebuildLane(DragLane);

	if (bMoveNeighbours)
	{
		// Los de al lado se desplazan lo mismo que este tramo: parejas antes/despues a igual posicion de la curva.
		TArray<FVector> Old, New;
		for (int32 Seg = DragAnchor - 1; Seg <= DragAnchor; ++Seg)
		{
			if (Seg < 0 || Seg + 1 >= Before.Anchors.Num()) { continue; }
			for (int32 k = 0; k <= 24; ++k)
			{
				Old.Add(TrafficCurve::Eval(Before.Anchors[Seg], Before.Anchors[Seg + 1], k / 24.0));
				New.Add(TrafficCurve::Eval(L.Anchors[Seg], L.Anchors[Seg + 1], k / 24.0));
			}
		}
		TArray<int32> Side;
		Neighbours(DragLane, DragGrab, Side);
		for (const int32 O : Side)
		{
			FTrafficLaneInfo& N = Net.Lanes[O];
			const FVector S0 = N.Start(), E0 = N.End();
			TArray<TPair<int32, bool>> AtStart, AtEnd;
			Joined(O, false, AtStart);
			Joined(O, true, AtEnd);
			const float Over = HeightOver(O);
			for (FVector& P : N.Control)
			{
				int32 Best = 0;
				for (int32 i = 1; i < Old.Num(); ++i)
				{
					if (FVector::DistSquared2D(Old[i], P) < FVector::DistSquared2D(Old[Best], P)) { Best = i; }
				}
				// Fuera del tramo (antes del primer punto o pasado el ultimo) no se mueve.
				if (Old.IsEmpty() || FVector::Dist2D(Old[Best], P) > 2200.f) { continue; }
				const FVector D = New[Best] - Old[Best];
				if (D.SizeSquared2D() < 1.0) { continue; }
				const float Z = P.Z;
				P += FVector(D.X, D.Y, 0.0);
				if (bStickToFloor) { P.Z = FloorZ(FVector(P.X, P.Y, Z), Z) + Over; }
			}
			N.DropCurve();
			N.bEdited = true;
			FTrafficNetworkSnapshot::Resample(N);
			const FVector DS = N.Start() - S0, DE = N.End() - E0;
			const auto Pull = [this, &Side](const TArray<TPair<int32, bool>>& Ends, const FVector& D)
			{
				if (D.Size() < 2.0) { return; }
				for (const TPair<int32, bool>& J : Ends)
				{
					if (J.Key != DragLane && !Side.Contains(J.Key)) { ShiftEnd(J.Key, J.Value, D, 4000.f); }
				}
			};
			Pull(AtStart, DS);
			Pull(AtEnd, DE);
		}
	}
}

void STrafficNetworkPanel::EndPart()
{
	if (!bDragging)
	{
		return;
	}
	bDragging = false;
	if (DragTotal.Size() < 3.0)
	{
		// Solo se ha pulsado: no es un cambio.
		for (const FUndo& U : UndoStack.Pop())
		{
			Net.Lanes[U.Lane] = U.Info;
		}
		GEditor->RedrawAllViewports();
		return;
	}
	const int32 Changed = UndoStack.Last().Num();
	FText Extra;
	FTrafficLaneInfo& L = Net.Lanes[DragLane];
	// Iman: un extremo suelto que se deja junto a otro carril se une a el.
	const bool bLast = DragAnchor == L.Anchors.Num() - 1, bFirst = DragAnchor == 0;
	if (DragPart == EPart::Anchor && ((bLast && L.Next.IsEmpty() && L.RingIn == INDEX_NONE) || (bFirst && L.Prev.IsEmpty() && L.RingOut == INDEX_NONE)))
	{
		const int32 O = EndNear(L.Anchors[DragAnchor].P, bLast, 300.f, DragLane);
		if (O != INDEX_NONE)
		{
			UndoStack.Last().Add({ O, Net.Lanes[O] });
			const int32 From = bLast ? DragLane : O, To = bLast ? O : DragLane;
			L.Anchors[DragAnchor].P = bLast ? Net.Lanes[O].Start() : Net.Lanes[O].End();
			TouchAnchor(DragLane, DragAnchor);
			RebuildLane(DragLane);
			Net.Lanes[From].Next.AddUnique(To);
			Net.Lanes[From].bLinksEdited = true;
			Extra = FText::Format(LOCTEXT("Snapped", " Unido a {0}."), FText::FromString(Net.Lanes[O].Name));
		}
	}
	AfterEdit(FText::Format(LOCTEXT("Moved", "Curva cambiada ({0} carriles).{1}"), Changed, Extra));
}

void STrafficNetworkPanel::InsertPoint(int32 Lane, int32 Seg, double T)
{
	if (!EnsureCurve(Lane))
	{
		return;
	}
	PushUndo({ Lane });
	FTrafficLaneInfo& L = Net.Lanes[Lane];
	const int32 New = TrafficCurve::Insert(L.Anchors, L.Inner, Seg, T);
	if (New == INDEX_NONE)
	{
		UndoStack.Pop();
		return;
	}
	RebuildLane(Lane);
	AfterEdit(LOCTEXT("Inserted", "Punto añadido."));
	ActiveAnchor = New;
}

void STrafficNetworkPanel::RemovePoint()
{
	if (!Alive(Selected) || ActiveAnchor == INDEX_NONE || !CanEdit())
	{
		return;
	}
	PushUndo({ Selected });
	FTrafficLaneInfo& L = Net.Lanes[Selected];
	if (!TrafficCurve::Remove(L.Anchors, L.Inner, ActiveAnchor))
	{
		UndoStack.Pop();
		Status = LOCTEXT("EndPoint", "Los extremos del carril no se quitan.");
		return;
	}
	const int32 Seg = ActiveAnchor - 1;
	ActiveAnchor = INDEX_NONE;
	RefreshSegment(Selected, Seg);
	RebuildLane(Selected);
	AfterEdit(LOCTEXT("Removed", "Punto quitado."));
}

void STrafficNetworkPanel::SmoothPoint()
{
	if (!Alive(Selected) || ActiveAnchor == INDEX_NONE || !CanEdit())
	{
		return;
	}
	const int32 Keep = ActiveAnchor;
	FTrafficLaneInfo& L = Net.Lanes[Selected];
	const bool bEnd = Keep == L.Anchors.Num() - 1, bStart = Keep == 0;
	TArray<TPair<int32, bool>> Ends;
	if (bStart || bEnd) { Joined(Selected, bEnd, Ends); }
	TArray<int32> Touched = { Selected };
	for (const TPair<int32, bool>& J : Ends) { EnsureCurve(J.Key); Touched.AddUnique(J.Key); }
	PushUndo(Touched);
	if (Ends.Num())
	{
		// En una junta se alisa teniendo en cuenta el carril que sigue: la direccion media de los dos.
		const TPair<int32, bool> J = Ends[0];
		const TArray<FTrafficAnchor>& O = Net.Lanes[J.Key].Anchors;
		const FVector Far = O.Num() > 1 ? (J.Value ? O[1].P : O[O.Num() - 2].P) : Net.Lanes[J.Key].Mid();
		const FVector Mine = bEnd ? L.Anchors[Keep - 1].P : L.Anchors[Keep + 1].P;
		FVector Dir = (bEnd ? Far - Mine : Mine - Far).GetSafeNormal();
		const auto Set = [this, &Dir](int32 Lane, int32 i, bool bIsEnd)
		{
			FTrafficLaneInfo& X = Net.Lanes[Lane];
			const FVector Other = bIsEnd ? X.Anchors[i - 1].P : X.Anchors[i + 1].P;
			const double Len = FVector::Dist(X.Anchors[i].P, Other) / 3.0;
			X.Anchors[i].Out = Dir * Len;
			X.Anchors[i].In = -Dir * Len;
			X.Anchors[i].bCorner = false;
			TouchAnchor(Lane, i);
			RebuildLane(Lane);
		};
		Set(Selected, Keep, bEnd);
		for (const TPair<int32, bool>& K : Ends)
		{
			if (Net.Lanes[K.Key].Anchors.Num() > 1 && K.Value == bEnd) { Set(K.Key, K.Value ? 0 : Net.Lanes[K.Key].Anchors.Num() - 1, !K.Value); }
		}
	}
	else
	{
		TrafficCurve::AutoTangent(L.Anchors, Keep);
		TouchAnchor(Selected, Keep);
		RebuildLane(Selected);
	}
	AfterEdit(LOCTEXT("SmoothedPt", "Punto alisado."));
	ActiveAnchor = Keep;
}

void STrafficNetworkPanel::Refit(float Factor)
{
	if (!Alive(Selected))
	{
		return;
	}
	// Solo cambia con que puntos se describe; la forma apenas (dentro de la tolerancia) y no se marca como cambio.
	FTrafficLaneInfo& L = Net.Lanes[Selected];
	FitTolerance = FMath::Clamp(FitTolerance * Factor, 2.f, 800.f);
	TrafficCurve::Fit(L.Control, FitTolerance, L.Anchors, L.Inner);
	ActiveAnchor = INDEX_NONE;
	Status = FText::Format(LOCTEXT("Refit", "{0} puntos."), L.Anchors.Num());
	GEditor->RedrawAllViewports();
}

void STrafficNetworkPanel::Connect(int32 From, int32 To, const FVector& RingPoint)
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
	if (A.IsRing() && B.IsRing())
	{
		Status = LOCTEXT("TwoRings", "Dos anillos no se unen entre sí.");
		return;
	}
	if (A.IsRing() || B.IsRing())
	{
		ConnectRing(A.IsRing() ? From : To, A.IsRing() ? To : From, B.IsRing(), RingPoint);
		return;
	}
	if (A.bClosed || B.bClosed)
	{
		return;
	}
	if (A.RingIn != INDEX_NONE)
	{
		Status = LOCTEXT("RingFirst", "Ese carril entra en una glorieta: quita antes esa conexión.");
		return;
	}
	// Soltado a mitad del carril, lejos de su comienzo: es una incorporacion.
	// Tambien si los dos van a la par y el otro empieza justo al lado: unirlos por el comienzo seria un giro en seco.
	const FVector ToStart = B.Start() - A.End();
	const bool bBeside = ToStart.Size() > 60.f && A.Points.Num() > 1
		&& FVector::DotProduct(ToStart.GetSafeNormal(), (A.Points.Last() - A.Points[A.Points.Num() - 2]).GetSafeNormal()) < 0.7;
	if (!A.bIntersectionEntry && (ToStart.Size() > 1500.f || bBeside) && FVector::Dist(RingPoint, B.Start()) > 1000.f)
	{
		ConnectMerge(From, To, RingPoint, FVector::Dist(RingPoint, A.End()) > 2000.f);
		return;
	}
	if (Net.Lanes[From].MergeTarget != INDEX_NONE)
	{
		const int32 Keep = Selected;
		Selected = From;
		SetEnd(EEnd::Continue);
		Selected = Keep;
		// Las referencias siguen valiendo: no se han anadido carriles.
	}
	if (A.bIntersectionEntry)
	{
		PushUndo({ From, To });
		Net.Lanes[From].Next.Add(To);
		Net.Lanes[From].bLinksEdited = true;
		AfterEdit(FText::Format(LOCTEXT("LinkedX", "{0} puede seguir por {1} al pasar el cruce."), FText::FromString(A.Name), FText::FromString(B.Name)));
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
		Status = LOCTEXT("Behind", "El segundo empieza detrás del final del primero: los coches tendrían que dar la vuelta. ¿Es al revés? Arrastra desde el segundo.");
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

int32 STrafficNetworkPanel::RingNear(const FVector& P, float MaxCm, FVector& OutPoint) const
{
	int32 Best = INDEX_NONE;
	float BestD = MaxCm;
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		if (!Alive(i) || !Net.Lanes[i].IsRing()) { continue; }
		const FVector Q = Net.NearestOnLane(i, P);
		const float D = FVector::Dist(Q, P);
		if (D < BestD)
		{
			BestD = D;
			Best = i;
			OutPoint = Q;
		}
	}
	return Best;
}

void STrafficNetworkPanel::ConnectRing(int32 Ring, int32 Lane, bool bIn, const FVector& RingPoint)
{
	bool bOuter = false;
	if (!bIn)
	{
		// Se sale siempre por el carril exterior del anillo.
		for (int32 Guard = 0; Guard < 4 && Alive(Net.Lanes[Ring].OuterRing); ++Guard) { Ring = Net.Lanes[Ring].OuterRing; bOuter = true; }
	}
	if (bIn && Net.Lanes[Lane].RingIn != INDEX_NONE)
	{
		Status = LOCTEXT("RingFirst2", "Ese carril ya entra en una glorieta: quita antes esa conexión.");
		return;
	}
	if (!bIn && Net.Lanes[Lane].RingOut != INDEX_NONE)
	{
		Status = LOCTEXT("RingFirst3", "Ese carril ya sale de una glorieta: quita antes esa conexión.");
		return;
	}
	const FVector Tip = bIn ? Net.Lanes[Lane].End() : Net.Lanes[Lane].Start();
	const TArray<FVector>& LP = Net.Lanes[Lane].Points;
	if (LP.Num() < 2) { return; }
	const FVector LaneDir = (bIn ? LP.Last() - LP[LP.Num() - 2] : LP[1] - LP[0]).GetSafeNormal();

	// Punto del anillo: el que se ha tocado. Si desde ahi habria que girar en seco, se mueve por el anillo hasta que el ramal
	// salga (o entre) en la direccion de la marcha.
	float S = 0.f;
	Net.NearestOnLane(Ring, RingPoint, &S);
	float TipS = 0.f;
	const FVector TipOnRing = Net.NearestOnLane(Ring, Tip, &TipS);
	const float Gap = FVector::Dist(Tip, TipOnRing);
	if (Gap > 8000.f)
	{
		Status = LOCTEXT("RingFar", "Está lejos del anillo: acerca antes el carril.");
		return;
	}
	FVector P = RingPoint, Dir;
	const auto Score = [&](float At)
	{
		FVector Q, D;
		Net.AtDistance(Ring, At, Q, D);
		const FVector To = bIn ? Q - Tip : Tip - Q;
		const FVector N = To.GetSafeNormal2D();
		// Lo peor de los dos giros del ramal: en el anillo y en el carril.
		return FMath::Min(FVector::DotProduct(N, D.GetSafeNormal2D()), FVector::DotProduct(N, LaneDir.GetSafeNormal2D()));
	};
	const double Limit = FMath::Cos(FMath::DegreesToRadians(45.0));
	bool bMoved = false;
	if (Score(S) < Limit)
	{
		const float Len = Net.Lanes[Ring].LengthCm;
		float BestS = S;
		double Best = Score(S);
		for (float Off = 0.f; Off <= FMath::Min(Len * 0.4f, 6000.f); Off += 200.f)
		{
			// Para salir, antes del carril; para entrar, despues.
			const float At = TipS + (bIn ? Off : -Off);
			const double V = Score(At);
			if (V > Best + 0.01) { Best = V; BestS = At; }
			if (Best >= Limit) { break; }
		}
		bMoved = !FMath::IsNearlyEqual(BestS, S, 100.f);
		S = BestS;
	}
	Net.AtDistance(Ring, S, P, Dir);
	if (Score(S) < 0.2)
	{
		Status = bIn ? LOCTEXT("RingTurnIn", "Desde ese carril habría que girar en seco para entrar. Cámbialo de dirección o dibuja el ramal.")
			: LOCTEXT("RingTurnOut", "Para llegar a ese carril habría que girar en seco al salir. Cámbialo de dirección o dibuja el ramal.");
		return;
	}
	const double Third = FVector::Dist(P, Tip) / 3.0;
	if (Third < 70.0)
	{
		Status = LOCTEXT("RingTouch", "El carril ya toca el anillo: acércalo un poco menos o elige otro punto.");
		return;
	}
	TArray<FTrafficAnchor> An;
	An.SetNum(2);
	An[0].P = bIn ? Tip : P;
	An[1].P = bIn ? P : Tip;
	An[0].Out = (bIn ? LaneDir : Dir) * Third;
	An[0].In = -An[0].Out;
	An[1].In = -(bIn ? Dir : LaneDir) * Third;
	An[1].Out = -An[1].In;
	TArray<TArray<FVector>> In;
	TrafficCurve::Sample(An[0], An[1], 300.f, In.AddDefaulted_GetRef());
	for (FVector& Q : In[0]) { if (bStickToFloor) { Q.Z = FloorZ(Q, Q.Z); } }
	TArray<FVector> C;
	TrafficCurve::Flatten(An, In, C);

	PushUndo({ Lane, Ring });
	const int32 New = Net.AddLane(C, FMath::Min(40.f, Net.Lanes[Lane].LimitKmh));
	{
		FTrafficLaneInfo Before = Net.Lanes[New];
		Before.bDeleted = true;
		UndoStack.Last().Add({ New, Before });
	}
	FTrafficLaneInfo& N = Net.Lanes[New];
	N.Anchors = An;
	N.Inner = In;
	N.Kind = ETrafficLaneKind::RoundaboutLink;
	if (bIn)
	{
		N.RingIn = Ring;
		N.Next = { Ring };
		Net.Lanes[Lane].Next.AddUnique(New);
		Net.Lanes[Lane].bLinksEdited = true;
		if (Net.Lanes[Lane].bOpenEnd)
		{
			Net.Lanes[Lane].bOpenEnd = false;
			Net.Lanes[Lane].bPropsEdited = true;
		}
	}
	else
	{
		N.RingOut = Ring;
		N.Next = { Lane };
	}
	const int32 RampLength = FMath::RoundToInt(N.LengthCm / 100.f);
	// La entrada es la prolongacion del carril: asi los coches frenan con tiempo.
	int32 Show = New;
	if (bIn)
	{
		const int32 Owner = Net.AbsorbRamp(New);
		if (Owner != INDEX_NONE) { Show = Owner; }
	}
	AfterEdit(FText::Format(bIn ? LOCTEXT("RampIn", "Entrada a la glorieta creada ({0} m).{1}") : LOCTEXT("RampOut", "Salida de la glorieta creada ({0} m).{1}"),
		RampLength, bMoved ? LOCTEXT("RampMoved", " La he colocado donde el giro es suave: puedes deslizarla por el anillo.") : FText::GetEmpty()));
	if (bOuter) { Status = FText::Format(LOCTEXT("RampOuter", "{0} Sale del anillo exterior: los coches de dentro se pasan a él antes de salir."), Status); }
	Select(Show, false);
}

STrafficNetworkPanel::EEnd STrafficNetworkPanel::EndOf(int32 Lane) const
{
	if (!Alive(Lane)) { return EEnd::Continue; }
	const FTrafficLaneInfo& L = Net.Lanes[Lane];
	return Alive(L.MergeTarget) ? EEnd::Merge : (L.bOpenEnd && L.Next.IsEmpty() ? EEnd::Out : EEnd::Continue);
}

int32 STrafficNetworkPanel::MergeCandidate(int32 Lane) const
{
	const FTrafficLaneInfo& L = Net.Lanes[Lane];
	if (L.Points.Num() < 2) { return INDEX_NONE; }
	const FVector P = L.End(), Dir = (L.Points.Last() - L.Points[L.Points.Num() - 2]).GetSafeNormal();
	int32 Best = INDEX_NONE;
	float BestD = 600.f;
	for (int32 i = 0; i < Net.Lanes.Num(); ++i)
	{
		const FTrafficLaneInfo& O = Net.Lanes[i];
		if (!Alive(i) || i == Lane || O.IsRing() || O.LengthCm < 1000.f || L.Next.Contains(i)) { continue; }
		float S = 0.f;
		const FVector Q = Net.NearestOnLane(i, P, &S);
		FVector A, D;
		Net.AtDistance(i, S, A, D);
		// Al lado, en el mismo sentido y con carril por delante.
		const float Dist = FVector::Dist2D(Q, P);
		if (Dist > 100.f && Dist < BestD && FMath::Abs(Q.Z - P.Z) < 200.f && FVector::DotProduct(D, Dir) > 0.85 && O.LengthCm - S > 1000.f)
		{
			BestD = Dist;
			Best = i;
		}
	}
	return Best;
}

bool STrafficNetworkPanel::IsDiverge(int32 From, const FVector& FromPoint, int32 To, const FVector& ToPoint) const
{
	if (!Alive(From) || !Alive(To) || From == To)
	{
		return false;
	}
	const FTrafficLaneInfo& A = Net.Lanes[From];
	const FTrafficLaneInfo& B = Net.Lanes[To];
	if (A.IsRing() || A.bClosed || A.Points.Num() < 2 || B.Points.Num() < 2 || FVector::Dist(FromPoint, A.End()) < 1500.f)
	{
		return false;
	}
	const FVector T = B.IsRing() || FVector::Dist(ToPoint, B.Start()) > 1500.f ? ToPoint : B.Start();
	const FVector Dir = (A.Points.Last() - A.Points[A.Points.Num() - 2]).GetSafeNormal();
	const double FromEnd = FVector::Dist(A.End(), T);
	if (FromEnd > 60.0 && (FromEnd > 12000.0 || FVector::DotProduct(Dir, (T - A.End()).GetSafeNormal()) < 0.0))
	{
		return true;
	}
	return (A.Next.Num() || A.RingIn != INDEX_NONE || A.MergeTarget != INDEX_NONE) && FVector::Dist(FromPoint, T) < 0.7 * FromEnd;
}

void STrafficNetworkPanel::Diverge(int32 From, const FVector& FromPoint, int32 To, const FVector& ToPoint)
{
	if (!CanEdit())
	{
		return;
	}
	if (Net.Lanes[From].bIntersectionEntry)
	{
		Status = LOCTEXT("DivergeCross", "Ese carril llega a un cruce: no se puede cortar.");
		return;
	}
	float S = 0.f;
	Net.NearestOnLane(From, FromPoint, &S);
	if (S < 1000.f || Net.Lanes[From].LengthCm - S < 1000.f)
	{
		Status = LOCTEXT("DivergeEdge", "Demasiado cerca del principio o del final de ese carril.");
		return;
	}
	TMap<int32, float> Group;
	Net.SplitGroup(From, S, Group);
	if (Group.Contains(To))
	{
		Status = LOCTEXT("DivergeSide", "Ese es el carril de al lado: los coches ya se cambian solos.");
		return;
	}
	const int32 Steps = UndoStack.Num();
	PushUndo(Net.SplitTouches(Group));
	const int32 NumOld = Net.Lanes.Num();
	TMap<int32, int32> Rest;
	Net.Split(Group, Rest);
	for (int32 i = NumOld; i < Net.Lanes.Num(); ++i)
	{
		FTrafficLaneInfo Before = Net.Lanes[i];
		Before.bDeleted = true;
		UndoStack.Last().Add({ i, Before });
	}
	Net.Recheck();
	const FTrafficLaneInfo& B = Net.Lanes[To];
	const bool bStart = !B.IsRing() && FVector::Dist(ToPoint, B.Start()) < 1500.f;
	// A un carril por el que ya llegan coches se entra incorporandose, no encima de ellos.
	if (!B.IsRing() && (!bStart || B.Prev.Num())) { ConnectMerge(From, To, ToPoint, true); }
	else { Connect(From, To, ToPoint); }
	if (UndoStack.Num() <= Steps + 1)
	{
		// No se puede unir: se deja como estaba, con el motivo a la vista.
		const FText Why = Status;
		Undo();
		Status = Why;
		return;
	}
	// Corte y union son un solo paso al deshacer.
	TArray<FUndo> One = UndoStack[Steps];
	for (int32 i = Steps + 1; i < UndoStack.Num(); ++i)
	{
		for (const FUndo& U : UndoStack[i])
		{
			if (!One.ContainsByPredicate([&U](const FUndo& X) { return X.Lane == U.Lane; })) { One.Add(U); }
		}
	}
	UndoStack.SetNum(Steps);
	UndoStack.Add(MoveTemp(One));
	Status = FText::Format(LOCTEXT("Diverged", "Desvío creado: {0} carriles cortados ahí. Sin guardar."), Group.Num());
}

void STrafficNetworkPanel::ConnectMerge(int32 From, int32 To, const FVector& Point, bool bNewStretch)
{
	const FTrafficLaneInfo& A = Net.Lanes[From];
	const FTrafficLaneInfo& B = Net.Lanes[To];
	if (A.Points.Num() < 2 || B.Points.Num() < 2)
	{
		return;
	}
	const FVector End = A.End(), DirA = (A.Points.Last() - A.Points[A.Points.Num() - 2]).GetSafeNormal();
	float S = 0.f;
	FVector Q, DirB;
	const FVector Side = Net.NearestOnLane(To, End, &S);
	Net.AtDistance(To, S, Q, DirB);
	const float Lateral = FVector::Dist2D(Side, End);
	if (FMath::Abs(Side.Z - End.Z) > 400.f)
	{
		Status = LOCTEXT("MergeLevel", "Están a distinta altura.");
		return;
	}
	// Ya va al lado y en el mismo sentido: se incorpora desde donde acaba.
	if (!bNewStretch && Lateral > 60.f && Lateral < 700.f && FVector::DotProduct(DirA, DirB) > 0.9 && !(A.bIntersectionExit && Net.NumJunctionEntries(A.Junction.Get()) > 1))
	{
		PushUndo({ From, To });
		FTrafficLaneInfo& L = Net.Lanes[From];
		L.MergeTarget = To;
		L.Kind = ETrafficLaneKind::Merge;
		L.bMergeEdited = true;
		if (L.Next.Num()) { L.Next.Reset(); L.bLinksEdited = true; }
		L.bOpenEnd = false;
		L.bPropsEdited = true;
		TidyJunctions({ From, To });
		AfterEdit(FText::Format(LOCTEXT("MergeSet", "Ahora se incorpora a {0}."), FText::FromString(Net.Lanes[To].Name)));
		return;
	}
	// Con hueco o en angulo: un tramo que se arrima al carril (a 3,3 m) en el punto elegido y se incorpora desde ahi.
	Net.NearestOnLane(To, Point, &S);
	FVector At, DirAt;
	Net.AtDistance(To, S, At, DirAt);
	const FVector Right = FVector::CrossProduct(FVector::UpVector, DirAt).GetSafeNormal();
	const double Sign = FVector::DotProduct(End - At, Right) >= 0.0 ? 1.0 : -1.0;
	const FVector T = At + Right * (Sign * 330.0);
	const float Gap = FVector::Dist(End, T);
	if (Gap > 15000.f)
	{
		Status = FText::Format(LOCTEXT("MergeFar", "Ese punto está a {0} m: suelta más cerca o dibuja el carril."), FMath::RoundToInt(Gap / 100.f));
		return;
	}
	const FVector To2 = (T - End).GetSafeNormal2D();
	if (Gap < 500.f || FVector::DotProduct(To2, DirA) < 0.5 || FVector::DotProduct(To2, DirAt) < 0.5)
	{
		Status = LOCTEXT("MergeTurn", "Desde ahí habría que girar en seco: suelta más adelante en el carril.");
		return;
	}
	if (B.LengthCm - S < 1500.f)
	{
		Status = LOCTEXT("MergeLate", "A ese carril le queda muy poco por delante: suelta más atrás.");
		return;
	}
	TArray<FTrafficAnchor> An;
	An.SetNum(2);
	An[0].P = End;
	An[0].Out = DirA * (Gap / 3.0);
	An[0].In = -An[0].Out;
	An[1].P = T;
	An[1].In = -DirAt * (Gap / 3.0);
	An[1].Out = -An[1].In;
	TArray<TArray<FVector>> In;
	TrafficCurve::Sample(An[0], An[1], 300.f, In.AddDefaulted_GetRef());
	for (FVector& P : In[0]) { if (bStickToFloor) { P.Z = FloorZ(P, P.Z); } }
	TArray<FVector> C;
	TrafficCurve::Flatten(An, In, C);
	PushUndo({ From, To });
	const int32 New = Net.AddLane(C, FMath::Min(Net.Lanes[From].LimitKmh, Net.Lanes[To].LimitKmh));
	{
		FTrafficLaneInfo Before = Net.Lanes[New];
		Before.bDeleted = true;
		UndoStack.Last().Add({ New, Before });
	}
	FTrafficLaneInfo& N = Net.Lanes[New];
	N.Anchors = An;
	N.Inner = In;
	N.Kind = ETrafficLaneKind::Merge;
	N.MergeTarget = To;
	N.bMergeEdited = true;
	FTrafficLaneInfo& L = Net.Lanes[From];
	if (L.MergeTarget != INDEX_NONE)
	{
		L.MergeTarget = INDEX_NONE;
		L.bMergeEdited = true;
		if (L.Kind == ETrafficLaneKind::Merge) { L.Kind = L.RingOut != INDEX_NONE ? ETrafficLaneKind::RoundaboutLink : ETrafficLaneKind::Normal; }
	}
	L.Next.AddUnique(New);
	L.bLinksEdited = true;
	L.bOpenEnd = false;
	L.bPropsEdited = true;
	TidyJunctions({ To });
	AfterEdit(FText::Format(LOCTEXT("MergeNew", "Incorporación creada ({0} m)."), FMath::RoundToInt(Net.Lanes[New].LengthCm / 100.f)));
	Select(New, false);
}

void STrafficNetworkPanel::TidyJunctions(const TArray<int32>& InLanes, bool bForce)
{
	TSet<TWeakObjectPtr<ATrafficIntersectionController>> Junctions;
	for (const int32 i : InLanes)
	{
		if (Net.Lanes.IsValidIndex(i) && Net.Lanes[i].Junction.IsValid()) { Junctions.Add(Net.Lanes[i].Junction); }
	}
	const auto Leave = [this](int32 i)
	{
		if (UndoStack.Num() && !UndoStack.Last().ContainsByPredicate([i](const FUndo& U) { return U.Lane == i; }))
		{
			UndoStack.Last().Add({ i, Net.Lanes[i] });
		}
		Net.LeaveJunction(i);
	};
	// Lo que se incorpora busca hueco por su cuenta: no espera la orden del cruce.
	for (const int32 i : InLanes)
	{
		if (Alive(i) && Net.Lanes[i].Kind == ETrafficLaneKind::Merge && Net.Lanes[i].Junction.IsValid()) { Leave(i); }
	}
	for (const TWeakObjectPtr<ATrafficIntersectionController>& J : Junctions)
	{
		if (!bForce && Net.NumJunctionEntries(J.Get()) > 1) { continue; }
		for (int32 i = 0; i < Net.Lanes.Num(); ++i)
		{
			if (Alive(i) && Net.Lanes[i].Junction == J) { Leave(i); }
		}
	}
}

void STrafficNetworkPanel::RemoveJunction()
{
	if (!Alive(Selected) || (!Net.Lanes[Selected].bIntersectionEntry && !Net.Lanes[Selected].bIntersectionExit) || !CanEdit())
	{
		return;
	}
	PushUndo({ Selected });
	if (Net.Lanes[Selected].Junction.IsValid()) { TidyJunctions({ Selected }, true); }
	else
	{
		// El cruce ya no existe y solo quedaba la marca: este carril y los que estaban unidos a el como parte del mismo cruce.
		TArray<int32> Old = { Selected };
		for (int32 q = 0; q < Old.Num(); ++q)
		{
			for (int32 i = 0; i < Net.Lanes.Num(); ++i)
			{
				const FTrafficLaneInfo& L = Net.Lanes[i];
				if (Alive(i) && !Old.Contains(i) && !L.Junction.IsValid() && (L.bIntersectionEntry || L.bIntersectionExit)
					&& (L.Next.Contains(Old[q]) || Net.Lanes[Old[q]].Next.Contains(i))) { Old.Add(i); }
			}
		}
		for (const int32 i : Old)
		{
			if (i != Selected) { UndoStack.Last().Add({ i, Net.Lanes[i] }); }
			Net.LeaveJunction(i);
		}
	}
	AfterEdit(LOCTEXT("JunctionGone", "Ya no es un cruce: los coches siguen sin ceder el paso."));
}

void STrafficNetworkPanel::SetEnd(EEnd End)
{
	if (!Alive(Selected) || End == EndOf(Selected) || !CanEdit())
	{
		return;
	}
	const FTrafficLaneInfo& S = Net.Lanes[Selected];
	if (S.IsRing() || S.RingIn != INDEX_NONE || (S.bIntersectionEntry && End != EEnd::Merge))
	{
		Status = LOCTEXT("EndFixed", "Ese carril acaba en una glorieta o un cruce: quita antes esa conexión.");
		return;
	}
	const int32 Target = End == EEnd::Merge ? MergeCandidate(Selected) : INDEX_NONE;
	if (End == EEnd::Merge && Target == INDEX_NONE)
	{
		Status = LOCTEXT("NoMerge", "No hay ningún carril al lado de su final en el mismo sentido.");
		return;
	}
	if (End == EEnd::Merge && S.bIntersectionExit && Net.NumJunctionEntries(S.Junction.Get()) > 1)
	{
		Status = LOCTEXT("MergeExit", "En este carril entran otros cediendo el paso. Con Conectar, arrastra desde su final hasta más adelante en el carril de al lado.");
		return;
	}
	PushUndo({ Selected });
	FTrafficLaneInfo& L = Net.Lanes[Selected];
	if (L.MergeTarget != Target || End == EEnd::Merge)
	{
		L.MergeTarget = Target;
		L.bMergeEdited = true;
	}
	if (L.Kind == ETrafficLaneKind::Merge || End == EEnd::Merge)
	{
		L.Kind = End == EEnd::Merge ? ETrafficLaneKind::Merge : (L.RingOut != INDEX_NONE ? ETrafficLaneKind::RoundaboutLink : ETrafficLaneKind::Normal);
	}
	if (End != EEnd::Continue && L.Next.Num())
	{
		L.Next.Reset();
		L.bLinksEdited = true;
	}
	L.bOpenEnd = End == EEnd::Out;
	L.bPropsEdited = true;
	if (End == EEnd::Merge) { TidyJunctions({ Selected, Target }); }
	AfterEdit(End == EEnd::Merge ? FText::Format(LOCTEXT("EndM", "Ahora se incorpora a {0}."), FText::FromString(Net.Lanes[Target].Name))
		: (End == EEnd::Out ? LOCTEXT("EndO", "Ahora la red acaba aquí.") : LOCTEXT("EndC", "Ya no se incorpora ni sale: conéctalo con el carril siguiente.")));
}

void STrafficNetworkPanel::Disconnect(int32 From, int32 To)
{
	if (!Alive(From) || !Alive(To))
	{
		return;
	}
	if (Net.Lanes[From].MergeTarget == To && !Net.Lanes[From].Next.Contains(To))
	{
		Selected = From;
		SetEnd(EEnd::Continue);
		return;
	}
	PushUndo({ From, To });
	FTrafficLaneInfo& A = Net.Lanes[From];
	FTrafficLaneInfo& B = Net.Lanes[To];
	if (A.IsRing())
	{
		B.RingOut = INDEX_NONE;
		B.bRingEdited = true;
		if (B.RingIn == INDEX_NONE) { B.Kind = ETrafficLaneKind::Normal; }
		if (A.Next.Remove(To) > 0) { A.bLinksEdited = true; }
	}
	else
	{
		A.Next.Remove(To);
		A.bLinksEdited = true;
		if (B.IsRing())
		{
			A.RingIn = INDEX_NONE;
			A.bRingEdited = true;
			if (A.RingOut == INDEX_NONE) { A.Kind = ETrafficLaneKind::Normal; }
		}
	}
	TidyJunctions({ From });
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
	// Cada clic es un punto de la curva, con tiradores suaves.
	TArray<FTrafficAnchor> An;
	for (const FVector& M : Marks)
	{
		FTrafficAnchor A;
		A.P = M;
		An.Add(A);
	}
	for (int32 i = 1; i + 1 < An.Num(); ++i) { TrafficCurve::AutoTangent(An, i); }
	TrafficCurve::AutoTangent(An, 0);
	TrafficCurve::AutoTangent(An, An.Num() - 1);
	const auto EndDir = [this](int32 Lane, bool bEnd)
	{
		const TArray<FVector>& P = Net.Lanes[Lane].Points;
		return P.Num() < 2 ? FVector::ZeroVector : (bEnd ? P.Last() - P[P.Num() - 2] : P[1] - P[0]).GetSafeNormal();
	};
	// Si sale de otro carril o llega a otro, lo hace en su misma direccion.
	if (const int32 F = EndNear(An[0].P, false, 60.f, INDEX_NONE); F != INDEX_NONE)
	{
		const double Len = An[0].Out.Size();
		An[0].Out = EndDir(F, true) * Len;
		An[0].In = -An[0].Out;
	}
	if (const int32 T = EndNear(An.Last().P, true, 60.f, INDEX_NONE); T != INDEX_NONE)
	{
		const double Len = An.Last().In.Size();
		An.Last().In = -EndDir(T, false) * Len;
		An.Last().Out = -An.Last().In;
	}
	// Si empieza o acaba en un anillo, sale o entra en la direccion de la marcha.
	FVector OnRing;
	int32 RingStart = EndNear(An[0].P, false, 60.f, INDEX_NONE) == INDEX_NONE ? RingNear(An[0].P, 120.f, OnRing) : INDEX_NONE;
	if (RingStart != INDEX_NONE)
	{
		for (int32 Guard = 0; Guard < 4 && Alive(Net.Lanes[RingStart].OuterRing); ++Guard) { RingStart = Net.Lanes[RingStart].OuterRing; }
		float S = 0.f;
		FVector Dir;
		An[0].P = Net.NearestOnLane(RingStart, An[0].P, &S);
		Net.AtDistance(RingStart, S, OnRing, Dir);
		An[0].Out = Dir * An[0].Out.Size();
		An[0].In = -An[0].Out;
	}
	const int32 RingEnd = EndNear(An.Last().P, true, 60.f, INDEX_NONE) == INDEX_NONE ? RingNear(An.Last().P, 120.f, OnRing) : INDEX_NONE;
	if (RingEnd != INDEX_NONE)
	{
		float S = 0.f;
		FVector Dir;
		An.Last().P = Net.NearestOnLane(RingEnd, An.Last().P, &S);
		Net.AtDistance(RingEnd, S, OnRing, Dir);
		An.Last().In = -Dir * An.Last().In.Size();
		An.Last().Out = -An.Last().In;
	}
	TArray<TArray<FVector>> In;
	for (int32 i = 0; i + 1 < An.Num(); ++i)
	{
		TArray<FVector>& Seg = In.AddDefaulted_GetRef();
		TrafficCurve::Sample(An[i], An[i + 1], 400.f, Seg);
		for (FVector& P : Seg) { if (bStickToFloor) { P.Z = FloorZ(P, P.Z); } }
	}
	TArray<FVector> C;
	TrafficCurve::Flatten(An, In, C);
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
	FString JoinedText;
	if (From != INDEX_NONE && Net.Lanes[From].RingIn == INDEX_NONE)
	{
		Net.Lanes[From].Next.AddUnique(New);
		Net.Lanes[From].bLinksEdited = true;
		JoinedText += TEXT(" Viene de ") + Net.Lanes[From].Name + TEXT(".");
	}
	if (To != INDEX_NONE && !Net.Lanes[To].IsRing())
	{
		Net.Lanes[New].Next.AddUnique(To);
		JoinedText += TEXT(" Sigue por ") + Net.Lanes[To].Name + TEXT(".");
	}
	if (RingStart != INDEX_NONE)
	{
		Net.Lanes[New].RingOut = RingStart;
		Net.Lanes[New].Kind = ETrafficLaneKind::RoundaboutLink;
		JoinedText += TEXT(" Sale de la glorieta.");
	}
	if (RingEnd != INDEX_NONE)
	{
		Net.Lanes[New].RingIn = RingEnd;
		Net.Lanes[New].Next = { RingEnd };
		Net.Lanes[New].Kind = ETrafficLaneKind::RoundaboutLink;
		JoinedText += TEXT(" Entra en la glorieta.");
	}
	AfterEdit(FText::FromString(FString::Printf(TEXT("Carril nuevo de %.0f m.%s"), Net.Lanes[New].LengthCm / 100.f, *JoinedText)));
	Net.Lanes[New].Anchors = An;
	Net.Lanes[New].Inner = In;
	Select(New, false);
}

void STrafficNetworkPanel::SetNoPhysics(int32 InLane, bool bOn)
{
	if (!Alive(InLane) || Net.Lanes[InLane].bNoPhysics == bOn || !CanEdit())
	{
		return;
	}
	PushUndo({ InLane });
	Net.Lanes[InLane].bNoPhysics = bOn;
	Net.Lanes[InLane].bPropsEdited = true;
	AfterEdit(bOn ? LOCTEXT("NoPhysOn", "Carril sin física: los coches van en modo simple.") : LOCTEXT("NoPhysOff", "Carril con física normal."));
}

void STrafficNetworkPanel::Erase(int32 InLane)
{
	if (!Alive(InLane))
	{
		return;
	}
	if (Net.Lanes[InLane].IsRing())
	{
		Status = LOCTEXT("EraseRing", "El anillo de una glorieta no se borra aquí.");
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
	TidyJunctions(Touched);
	AfterEdit(FText::Format(LOCTEXT("Erased", "{0} borrado."), FText::FromString(Net.Lanes[InLane].Name)));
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
	if (bDragging && UndoStack.Num())
	{
		for (const FUndo& U : UndoStack.Last())
		{
			if (U.Lane != DragLane) { Polyline(Net.Lanes[U.Lane].Points, FLinearColor(1.f, 0.75f, 0.1f), 4.f); }
		}
	}
	if (Tool == ETrafficTool::Edit && Alive(Selected))
	{
		const TArray<FTrafficAnchor>& A = Net.Lanes[Selected].Anchors;
		for (int32 i = 0; i < A.Num(); ++i)
		{
			const bool bActive = i == ActiveAnchor, bHot = HoverPart == EPart::Anchor && i == HoverAnchor;
			// Borde oscuro para que se distinga sobre cualquier fondo.
			PDI->DrawPoint(A[i].P + Up, FLinearColor::Black, bActive || bHot ? 20.f : 15.f, SDPG_Foreground);
			PDI->DrawPoint(A[i].P + Up, bActive ? FLinearColor(1.f, 0.4f, 0.05f) : (A[i].bCorner ? FLinearColor(1.f, 0.1f, 0.1f) : FLinearColor(1.f, 0.9f, 0.2f)), bActive || bHot ? 15.f : 11.f, SDPG_Foreground);
		}
		if (A.IsValidIndex(ActiveAnchor))
		{
			const FTrafficAnchor& X = A[ActiveAnchor];
			const auto Draw = [&](const FVector& H, EPart Part)
			{
				const bool bHot = HoverPart == Part;
				PDI->DrawLine(X.P + Up, X.P + H + Up, FLinearColor(0.1f, 0.9f, 1.f), SDPG_Foreground, 3.f, 0.f, true);
				PDI->DrawPoint(X.P + H + Up, FLinearColor::Black, bHot ? 18.f : 14.f, SDPG_Foreground);
				PDI->DrawPoint(X.P + H + Up, FLinearColor(0.1f, 0.9f, 1.f), bHot ? 13.f : 10.f, SDPG_Foreground);
			};
			if (ActiveAnchor > 0) { Draw(X.In, EPart::In); }
			if (ActiveAnchor + 1 < A.Num()) { Draw(X.Out, EPart::Out); }
		}
	}
	if (bDragging)
	{
		return;
	}
	if (Alive(HoverLane))
	{
		if (Tool != ETrafficTool::Edit || HoverLane != Selected)
		{
			Polyline(Net.Lanes[HoverLane].Points, Tool == ETrafficTool::Erase ? FLinearColor(1.f, 0.1f, 0.1f) : FLinearColor(1.f, 0.9f, 0.3f), 5.f);
		}
		else if (HoverPart == EPart::None)
		{
			// Aqui se anadiria un punto con doble clic.
			PDI->DrawPoint(HoverPoint + Up, FLinearColor(0.3f, 1.f, 0.4f), 10.f, SDPG_Foreground);
		}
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
				const auto Mark = [&](int32 From, int32 To)
				{
					const bool bHot = From == HoverFrom && To == HoverTo;
					PDI->DrawPoint(LinkMark(From, To) + Up * 2.f, bHot ? FLinearColor(1.f, 0.1f, 0.1f) : FLinearColor::White, bHot ? 18.f : 11.f, SDPG_Foreground);
				};
				for (const int32 N : L.Next) { Mark(i, N); }
				if (Alive(L.RingOut)) { Mark(L.RingOut, i); }
				if (Alive(L.MergeTarget)) { Mark(i, L.MergeTarget); }
			}
		}
	}
	if (Alive(ConnectFrom))
	{
		const bool bOver = Alive(HoverLane) && HoverLane != ConnectFrom;
		const bool bMid = bOver && (Net.Lanes[HoverLane].bClosed || FVector::Dist(HoverPoint, Net.Lanes[HoverLane].Start()) > 1500.f);
		const FVector To = bOver ? (bMid ? HoverPoint : Net.Lanes[HoverLane].Start()) : (bCursorOnGround ? CursorGround : Net.Lanes[ConnectFrom].End());
		const FVector Origin = bOver && IsDiverge(ConnectFrom, ConnectPoint, HoverLane, HoverPoint) ? ConnectPoint : Net.Lanes[ConnectFrom].End();
		PDI->DrawLine(Origin + Up * 2.f, To + Up * 2.f, FLinearColor(0.15f, 1.f, 0.35f), SDPG_Foreground, 6.f, 0.f, true);
	}
	if (Tool == ETrafficTool::Draw)
	{
		FTrafficLaneInfo Tmp;
		Tmp.Control = Drawing;
		if (bCursorOnGround)
		{
			const int32 Near = EndNear(CursorGround, Drawing.Num() > 0, 400.f, INDEX_NONE);
			FVector P = Near == INDEX_NONE ? CursorGround : (Drawing.Num() > 0 ? Net.Lanes[Near].Start() : Net.Lanes[Near].End());
			const bool bSnap = Near != INDEX_NONE || RingNear(CursorGround, 250.f, P) != INDEX_NONE;
			Tmp.Control.Add(P);
			PDI->DrawPoint(P + Up, bSnap ? FLinearColor(0.1f, 1.f, 0.3f) : FLinearColor(1.f, 0.5f, 0.1f), bSnap ? 22.f : 14.f, SDPG_Foreground);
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
	if (A[0] == TEXT("puntos") && A.Num() >= 2)
	{
		const int32 L = Find(A[1]);
		if (L == INDEX_NONE) { return TEXT("no existe"); }
		Select(L, A.Num() > 2);
		EnsureCurve(L);
		// Error de la curva respecto a los puntos originales.
		double Max = 0.0;
		const FTrafficLaneInfo& X = Net.Lanes[L];
		for (const FVector& P : X.Control)
		{
			int32 Seg; double T;
			TrafficCurve::Closest(X.Anchors, P, Seg, T);
			Max = FMath::Max(Max, FVector::Dist2D(TrafficCurve::Eval(X.Anchors[Seg], X.Anchors[Seg + 1], T), P));
		}
		int32 Corners = 0;
		for (const FTrafficAnchor& An : X.Anchors) { Corners += An.bCorner ? 1 : 0; }
		return FString::Printf(TEXT("%d puntos de %d, %d quiebros, error %.0f cm"), X.Anchors.Num(), X.Control.Num(), Corners, Max) + State();
	}
	if ((A[0] == TEXT("mover") || A[0] == TEXT("tirador")) && A.Num() >= 5)
	{
		const int32 L = Find(A[1]);
		if (L == INDEX_NONE || !EnsureCurve(L)) { return TEXT("no existe"); }
		Select(L, false);
		const int32 P = FMath::Clamp(FCString::Atoi(*A[2]), 0, Net.Lanes[L].Anchors.Num() - 1);
		ActiveAnchor = P;
		const FVector Before = Net.Lanes[L].Anchors[P].P;
		const bool bNeigh = bMoveNeighbours;
		bMoveNeighbours = A.Num() > 5;
		BeginPart(L, P, A[0] == TEXT("mover") ? EPart::Anchor : EPart::Out, Before);
		const FVector D(FCString::Atof(*A[3]), FCString::Atof(*A[4]), 0.f);
		MovePart(D * 0.5, false);
		MovePart(D, false);
		EndPart();
		bMoveNeighbours = bNeigh;
		TArray<TPair<int32, bool>> S, N;
		Joined(L, false, S);
		Joined(L, true, N);
		return FString::Printf(TEXT("punto %d de %d movido %s, unidos al comienzo %d y al final %d"), P, Net.Lanes[L].Anchors.Num(), *(Net.Lanes[L].Anchors[P].P - Before).ToCompactString(), S.Num(), N.Num()) + State();
	}
	if (A[0] == TEXT("insertar") && A.Num() >= 3) { const int32 L = Find(A[1]); if (L != INDEX_NONE) { Select(L, false); InsertPoint(L, FCString::Atoi(*A[2]), 0.5); } return State(); }
	if (A[0] == TEXT("quitarpunto") && A.Num() >= 3) { Select(Find(A[1]), false); ActiveAnchor = FCString::Atoi(*A[2]); RemovePoint(); return State(); }
	if (A[0] == TEXT("alisar") && A.Num() >= 3) { Select(Find(A[1]), false); ActiveAnchor = FCString::Atoi(*A[2]); SmoothPoint(); return State(); }
	if (A[0] == TEXT("activar") && A.Num() >= 3) { Select(Find(A[1]), false); ActiveAnchor = FCString::Atoi(*A[2]); GEditor->RedrawAllViewports(); return State(); }
	if (A[0] == TEXT("giro") && A.Num() >= 2)
	{
		// Quiebro mayor del carril, en grados cada 4 m.
		const int32 L = Find(A[1]);
		double Max = 0.0;
		if (Alive(L))
		{
			const TArray<FVector>& P = Net.Lanes[L].Points;
			for (int32 i = 2; i < P.Num(); ++i)
			{
				Max = FMath::Max(Max, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector::DotProduct((P[i - 1] - P[i - 2]).GetSafeNormal2D(), (P[i] - P[i - 1]).GetSafeNormal2D()), -1.0, 1.0))));
			}
		}
		return FString::Printf(TEXT("giro maximo %.1f grados, final a %.0f cm del anillo"), Max,
			Alive(L) && Alive(Net.Lanes[L].RingIn) ? FVector::Dist(Net.Lanes[L].End(), Net.NearestOnLane(Net.Lanes[L].RingIn, Net.Lanes[L].End())) : -1.0) + State();
	}
	if (A[0] == TEXT("final") && A.Num() >= 3)
	{
		Select(Find(A[1]), false);
		SetEnd(A[2] == TEXT("incorpora") ? EEnd::Merge : (A[2] == TEXT("fin") ? EEnd::Out : EEnd::Continue));
		return Details().ToString() + State();
	}
	if (A[0] == TEXT("desvio") && A.Num() >= 5)
	{
		// desvio Desde metros Hasta metros
		const int32 X = Find(A[1]), Y = Find(A[3]);
		if (!Alive(X) || !Alive(Y)) { return TEXT("no existe"); }
		FVector P, Q, Dir;
		Net.AtDistance(X, FCString::Atof(*A[2]) * 100.f, P, Dir);
		Net.AtDistance(Y, FCString::Atof(*A[4]) * 100.f, Q, Dir);
		const bool bIs = IsDiverge(X, P, Y, Q);
		if (bIs) { Diverge(X, P, Y, Q); }
		return FString(bIs ? TEXT("desvio ") : TEXT("no es desvio ")) + State();
	}
	if (A[0] == TEXT("absorber"))
	{
		// Entradas cortas a glorietas ya dibujadas: se unen a su carril.
		TArray<int32> All;
		for (int32 i = 0; i < Net.Lanes.Num(); ++i) { All.Add(i); }
		PushUndo(All);
		FString Out;
		for (const int32 i : All)
		{
			const int32 Owner = Net.RampOwner(i);
			if (Owner != INDEX_NONE) { Out += FString::Printf(TEXT(" %s->%s"), *Net.Lanes[i].Name, *Net.Lanes[Owner].Name); Net.AbsorbRamp(i); }
		}
		if (Out.IsEmpty()) { UndoStack.Pop(); }
		else { AfterEdit(LOCTEXT("Absorbed", "Entradas cortas unidas a su carril.")); }
		return Out + State();
	}
	if (A[0] == TEXT("sincruce") && A.Num() >= 2) { Select(Find(A[1]), false); RemoveJunction(); return Details().ToString() + State(); }
	if (A[0] == TEXT("glorietas"))
	{
		FString Out;
		for (int32 i = 0; i < Net.Lanes.Num() && Out.Len() < 900; ++i)
		{
			if (Alive(i) && (Net.Lanes[i].RingIn != INDEX_NONE || Net.Lanes[i].RingOut != INDEX_NONE))
			{
				Out += FString::Printf(TEXT(" %s(%s%s)"), *Net.Lanes[i].Name, Alive(Net.Lanes[i].RingIn) ? *(TEXT(">") + Net.Lanes[Net.Lanes[i].RingIn].Name) : TEXT(""), Alive(Net.Lanes[i].RingOut) ? *(TEXT("<") + Net.Lanes[Net.Lanes[i].RingOut].Name) : TEXT(""));
			}
		}
		return Out;
	}
	if (A[0] == TEXT("conectar") && A.Num() >= 3)
	{
		const int32 X = Find(A[1]), Y = Find(A[2]);
		if (!Alive(X) || !Alive(Y)) { return TEXT("no existe"); }
		// Punto del anillo: el mas cercano al carril (o el que este a N metros antes, si se da).
		const int32 Ring = Net.Lanes[X].IsRing() ? X : Y, Lane = Ring == X ? Y : X;
		float S = 0.f;
		FVector P, D;
		if (!Net.Lanes[Ring].IsRing())
		{
			// Carril a carril: con metros, se suelta a esa distancia por delante de donde acaba el primero.
			if (A.Num() > 3)
			{
				Net.NearestOnLane(Y, Net.Lanes[X].End(), &S);
				Net.AtDistance(Y, S + FCString::Atof(*A[3]) * 100.f, P, D);
				Connect(X, Y, P);
			}
			else { Connect(X, Y, Net.Lanes[Y].Start()); }
			return State();
		}
		Net.NearestOnLane(Ring, Ring == X ? Net.Lanes[Lane].Start() : Net.Lanes[Lane].End(), &S);
		Net.AtDistance(Ring, S + (A.Num() > 3 ? FCString::Atof(*A[3]) * 100.f : 0.f), P, D);
		Connect(X, Y, P);
		return State();
	}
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
	if (A[0] == TEXT("sinfisica") && A.Num() >= 3) { const int32 L = Find(A[1]); if (L == INDEX_NONE) { return TEXT("no existe"); } SetNoPhysics(L, A[2] != TEXT("0")); return Details().ToString() + State(); }
	if (A[0] == TEXT("leer")) { Reload(); return State(); }
	if (A[0] == TEXT("arriba")) { ViewFromAbove(); return State(); }
	if (A[0] == TEXT("ver") && A.Num() >= 2) { Select(Find(A[1]), true); return Details().ToString() + State(); }
	return TEXT("orden desconocida");
}

#undef LOCTEXT_NAMESPACE
