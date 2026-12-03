#include "PhaseEdMode.h"
#include "SPhasePanel.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "EditorModeManager.h"
#include "EditorViewportClient.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "SceneManagement.h"
#include "SceneView.h"
#include "Toolkits/BaseToolkit.h"
#include "Toolkits/ToolkitManager.h"

#define LOCTEXT_NAMESPACE "PhaseEdMode"

const FEditorModeID FPhaseEdMode::Id(TEXT("EM_DrivePhases"));

class FPhaseToolkit : public FModeToolkit
{
public:
	virtual void Init(const TSharedPtr<IToolkitHost>& Host) override
	{
		Panel = SNew(SPhasePanel);
		FModeToolkit::Init(Host);
	}
	virtual FName GetToolkitFName() const override { return FName("DrivePhaseMode"); }
	virtual FText GetBaseToolkitName() const override { return LOCTEXT("Name", "Fases de obra"); }
	virtual FEdMode* GetEditorMode() const override { return GLevelEditorModeTools().GetActiveMode(FPhaseEdMode::Id); }
	virtual TSharedPtr<SWidget> GetInlineContent() const override { return Panel; }

	TSharedPtr<SPhasePanel> Panel;
};

void FPhaseEdMode::Enter()
{
	FEdMode::Enter();
	if (!Toolkit.IsValid())
	{
		Toolkit = MakeShareable(new FPhaseToolkit);
		Toolkit->Init(Owner->GetToolkitHost());
	}
}

void FPhaseEdMode::Exit()
{
	if (Toolkit.IsValid())
	{
		FToolkitManager::Get().CloseToolkit(Toolkit.ToSharedRef());
		Toolkit.Reset();
	}
	FEdMode::Exit();
}

TSharedPtr<SPhasePanel> FPhaseEdMode::Panel() const
{
	return Toolkit.IsValid() ? StaticCastSharedPtr<FPhaseToolkit>(Toolkit)->Panel : nullptr;
}

bool FPhaseEdMode::HandleClick(FEditorViewportClient* Client, HHitProxy* HitProxy, const FViewportClick& Click)
{
	TSharedPtr<SPhasePanel> P = Panel();
	if (!P || !P->IsPainting() || Click.GetKey() != EKeys::LeftMouseButton || !HitProxy || !HitProxy->IsA(HActor::StaticGetType()))
	{
		return false;
	}
	P->Paint(static_cast<HActor*>(HitProxy)->Actor, Click.IsShiftDown());
	return true;
}

void FPhaseEdMode::Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI)
{
	FEdMode::Render(View, Viewport, PDI);
	TSharedPtr<SPhasePanel> P = Panel();
	if (!P || !View || (PDI && PDI->IsHitTesting()))
	{
		return;
	}
	TArray<TPair<FBox, FLinearColor>> Boxes;
	P->GetColored(Boxes);
	for (const TPair<FBox, FLinearColor>& B : Boxes)
	{
		if (View->ViewFrustum.IntersectBox(B.Key.GetCenter(), B.Key.GetExtent()))
		{
			DrawWireBox(PDI, B.Key, B.Value, SDPG_World);
		}
	}
}

void FPhaseEdMode::DrawHUD(FEditorViewportClient* Client, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas)
{
	FEdMode::DrawHUD(Client, Viewport, View, Canvas);
	TSharedPtr<SPhasePanel> P = Panel();
	if (P && P->IsPainting() && Canvas)
	{
		FCanvasTextItem T(FVector2D(16.f, 48.f), P->PaintLabel(), GEngine->GetMediumFont(), FLinearColor(1.f, 0.85f, 0.2f));
		T.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(T);
	}
}

#undef LOCTEXT_NAMESPACE
