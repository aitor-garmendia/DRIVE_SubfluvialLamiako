// Modo del editor "Trafico" (como Landscape o Foliage): carriles que se mueven, conectan, dibujan y borran con el raton.
#pragma once

#include "CoreMinimal.h"
#include "EdMode.h"

class STrafficNetworkPanel;

class FTrafficNetworkEdMode : public FEdMode
{
public:
	static const FEditorModeID Id;

	virtual void Enter() override;
	virtual void Exit() override;
	virtual bool UsesToolkits() const override { return true; }
	virtual bool MouseMove(FEditorViewportClient* Client, FViewport* Viewport, int32 X, int32 Y) override;
	virtual bool CapturedMouseMove(FEditorViewportClient* Client, FViewport* Viewport, int32 X, int32 Y) override;
	virtual bool InputKey(FEditorViewportClient* Client, FViewport* Viewport, FKey Key, EInputEvent Event) override;
	virtual bool LostFocus(FEditorViewportClient* Client, FViewport* Viewport) override;
	virtual bool DisallowMouseDeltaTracking() const override { return bActive; }
	virtual bool HandleClick(FEditorViewportClient* Client, HHitProxy* HitProxy, const FViewportClick& Click) override { return true; }
	virtual void Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI) override;
	virtual void DrawHUD(FEditorViewportClient* Client, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas) override;
	virtual bool UsesTransformWidget() const override { return false; }
	virtual bool ShouldDrawWidget() const override { return false; }
	/** Dentro del modo no se seleccionan piezas del mapa: asi no se mueve ninguna sin querer. */
	virtual bool IsSelectionAllowed(AActor* InActor, bool bInSelection) const override { return !bInSelection; }

	TSharedPtr<STrafficNetworkPanel> Panel() const;

private:
	static bool Ray(FEditorViewportClient* Client, int32 X, int32 Y, FVector& Origin, FVector& Direction);
	void Finish(FEditorViewportClient* Client, FViewport* Viewport);
	bool bActive = false;
};
