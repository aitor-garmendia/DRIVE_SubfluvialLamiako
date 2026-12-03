// Modo del editor "Fases de obra" (como Foliage): pincel para poner la fase a las piezas haciendo clic en la vista.
#pragma once

#include "CoreMinimal.h"
#include "EdMode.h"

class SPhasePanel;

class FPhaseEdMode : public FEdMode
{
public:
	static const FEditorModeID Id;

	virtual void Enter() override;
	virtual void Exit() override;
	virtual bool UsesToolkits() const override { return true; }
	virtual bool HandleClick(FEditorViewportClient* Client, HHitProxy* HitProxy, const FViewportClick& Click) override;
	virtual void Render(const FSceneView* View, FViewport* Viewport, FPrimitiveDrawInterface* PDI) override;
	virtual void DrawHUD(FEditorViewportClient* Client, FViewport* Viewport, const FSceneView* View, FCanvas* Canvas) override;

private:
	TSharedPtr<SPhasePanel> Panel() const;
};
