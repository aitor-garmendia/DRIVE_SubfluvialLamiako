#include "TrafficNetworkEdMode.h"
#include "STrafficNetworkPanel.h"
#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "EditorViewportClient.h"
#include "Engine/Engine.h"
#include "SceneView.h"
#include "Toolkits/BaseToolkit.h"
#include "Toolkits/ToolkitManager.h"
#include "UnrealClient.h"

#define LOCTEXT_NAMESPACE "TrafficNetworkEdMode"

const FEditorModeID FTrafficNetworkEdMode::Id(TEXT("EM_DriveTraffic"));

class FTrafficNetworkToolkit : public FModeToolkit
{
public:
	virtual void Init(const TSharedPtr<IToolkitHost>& Host) override
	{
		Panel = SNew(STrafficNetworkPanel);
		FModeToolkit::Init(Host);
	}
	virtual FName GetToolkitFName() const override { return FName("DriveTrafficMode"); }
	virtual FText GetBaseToolkitName() const override { return LOCTEXT("Name", "Tráfico"); }
	virtual FEdMode* GetEditorMode() const override { return GLevelEditorModeTools().GetActiveMode(FTrafficNetworkEdMode::Id); }
	virtual TSharedPtr<SWidget> GetInlineContent() const override { return Panel; }

	TSharedPtr<STrafficNetworkPanel> Panel;
};

void FTrafficNetworkEdMode::Enter()
{
	FEdMode::Enter();
	if (!Toolkit.IsValid())
	{
		Toolkit = MakeShareable(new FTrafficNetworkToolkit);
		Toolkit->Init(Owner->GetToolkitHost());
	}
	GEditor->SelectNone(false, true);
	if (TSharedPtr<STrafficNetworkPanel> P = Panel())
	{
		P->Reload();
	}
}

void FTrafficNetworkEdMode::Exit()
{
	bActive = false;
	if (TSharedPtr<STrafficNetworkPanel> P = Panel())
	{
		P->AskToSave();
		P->ClearDrawing();
	}
	if (Toolkit.IsValid())
	{
		FToolkitManager::Get().CloseToolkit(Toolkit.ToSharedRef());
		Toolkit.Reset();
	}
	FEdMode::Exit();
}

TSharedPtr<STrafficNetworkPanel> FTrafficNetworkEdMode::Panel() const
{
	return Toolkit.IsValid() ? StaticCastSharedPtr<FTrafficNetworkToolkit>(Toolkit)->Panel : nullptr;
}

bool FTrafficNetworkEdMode::Ray(FEditorViewportClient* Client, int32 X, int32 Y, FVector& Origin, FVector& Direction)
{
	if (!Client || !Client->Viewport)
	{
		return false;
	}
	FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(Client->Viewport, Client->GetScene(), Client->EngineShowFlags).SetRealtimeUpdate(Client->IsRealtime()));
	FSceneView* View = Client->CalcSceneView(&Family);
	if (!View)
	{
		return false;
	}
	const FViewportCursorLocation Cursor(View, Client, X, Y);
	Origin = Cursor.GetOrigin();
	Direction = Cursor.GetDirection();
	return true;
}

bool FTrafficNetworkEdMode::MouseMove(FEditorViewportClient* Client, FViewport* Viewport, int32 X, int32 Y)
{
	FVector O, D;
	TSharedPtr<STrafficNetworkPanel> P = Panel();
	if (P && !bActive && Ray(Client, X, Y, O, D))
	{
		P->Hover(O, D);
		Client->Invalidate(false, false);
	}
	return false;
}

bool FTrafficNetworkEdMode::CapturedMouseMove(FEditorViewportClient* Client, FViewport* Viewport, int32 X, int32 Y)
{
	FVector O, D;
	TSharedPtr<STrafficNetworkPanel> P = Panel();
	if (P && bActive && Ray(Client, X, Y, O, D))
	{
		P->Drag(O, D, Viewport->KeyState(EKeys::LeftShift) || Viewport->KeyState(EKeys::RightShift));
		Client->Invalidate(false, false);
		return true;
	}
	return false;
}

void FTrafficNetworkEdMode::Finish(FEditorViewportClient* Client, FViewport* Viewport)
{
	if (!bActive)
	{
		return;
	}
	bActive = false;
	FVector O, D;
	TSharedPtr<STrafficNetworkPanel> P = Panel();
	if (P && Ray(Client, Viewport->GetMouseX(), Viewport->GetMouseY(), O, D))
	{
		P->Release(O, D);
	}
	Viewport->CaptureMouse(false);
	Client->Invalidate(false, false);
}

bool FTrafficNetworkEdMode::InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event)
{
	TSharedPtr<STrafficNetworkPanel> P = Panel();
	if (!P)
	{
		return false;
	}
	if (Key == EKeys::LeftMouseButton)
	{
		// Con el boton derecho o Alt se maneja la camara, como siempre.
		const bool bCamera = Viewport->KeyState(EKeys::RightMouseButton) || Viewport->KeyState(EKeys::MiddleMouseButton)
			|| Viewport->KeyState(EKeys::LeftAlt) || Viewport->KeyState(EKeys::RightAlt);
		if ((Event == IE_Pressed || Event == IE_DoubleClick) && !bCamera)
		{
			FVector O, D;
			if (Ray(Client, Viewport->GetMouseX(), Viewport->GetMouseY(), O, D) && P->Press(O, D, Event == IE_DoubleClick, Viewport->KeyState(EKeys::LeftControl) || Viewport->KeyState(EKeys::RightControl)))
			{
				bActive = true;
				Viewport->CaptureMouse(true);
				Client->Invalidate(false, false);
				return true;
			}
		}
		else if (Event == IE_Released && bActive)
		{
			Finish(Client, Viewport);
			return true;
		}
		return false;
	}
	if (Event == IE_Pressed)
	{
		const bool bCtrl = Viewport->KeyState(EKeys::LeftControl) || Viewport->KeyState(EKeys::RightControl);
		if (P->Key(Key, bCtrl))
		{
			Client->Invalidate(false, false);
			return true;
		}
	}
	return false;
}

bool FTrafficNetworkEdMode::LostFocus(FEditorViewportClient* Client, FViewport* Viewport)
{
	Finish(Client, Viewport);
	return false;
}

void FTrafficNetworkEdMode::Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI)
{
	FEdMode::Render(View, Viewport, PDI);
	if (TSharedPtr<STrafficNetworkPanel> P = Panel())
	{
		P->RenderTools(View, PDI);
	}
}

void FTrafficNetworkEdMode::DrawHUD(FEditorViewportClient* Client, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas)
{
	FEdMode::DrawHUD(Client, Viewport, View, Canvas);
	TSharedPtr<STrafficNetworkPanel> P = Panel();
	if (!P || !View || !Canvas)
	{
		return;
	}
	const auto Text = [Canvas](const FVector2D& At, const FText& T, const FLinearColor& C)
	{
		FCanvasTextItem Item(At, T, GEngine->GetMediumFont(), C);
		Item.EnableShadow(FLinearColor::Black);
		Canvas->DrawItem(Item);
	};
	Text(FVector2D(16.f, 48.f), P->Hint(), FLinearColor(1.f, 0.85f, 0.3f));
	TArray<TTuple<FVector, FString, FLinearColor>> Labels;
	P->GetLabels(Labels);
	const float Scale = 1.f / FMath::Max(0.1f, Canvas->GetDPIScale());
	for (const TTuple<FVector, FString, FLinearColor>& L : Labels)
	{
		FVector2D Pix;
		if (View->WorldToPixel(L.Get<0>() + FVector(0.f, 0.f, 150.f), Pix))
		{
			Text(Pix * Scale, FText::FromString(L.Get<1>()), L.Get<2>());
		}
	}
}

#undef LOCTEXT_NAMESPACE
