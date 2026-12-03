#pragma once

#include "CoreMinimal.h"
#include "TrafficNetworkSnapshot.h"
#include "Components/LineBatchComponent.h"
#include "UObject/StrongObjectPtr.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Views/SListView.h"

class FPrimitiveDrawInterface;
class FSceneView;
class UWorld;

enum class ETrafficTool : uint8 { Move, Connect, Draw, Erase };

/** Editor de carriles: las cuatro herramientas, sus datos y lo que se pinta en la vista. El modo le pasa el raton y el teclado. */
class STrafficNetworkPanel : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(STrafficNetworkPanel) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~STrafficNetworkPanel() override;

	void Reload();
	void ClearDrawing();
	/** Al salir del modo: pregunta si hay cambios sin guardar. */
	void AskToSave();

	// ---- Raton y teclado (los llama el modo) ----
	void Hover(const FVector& Origin, const FVector& Direction);
	bool Press(const FVector& Origin, const FVector& Direction, bool bDoubleClick);
	void Drag(const FVector& Origin, const FVector& Direction);
	void Release(const FVector& Origin, const FVector& Direction);
	bool Key(const FKey& Key, bool bCtrl);
	void RenderTools(const FSceneView* View, FPrimitiveDrawInterface* PDI) const;
	void GetLabels(TArray<TTuple<FVector, FString, FLinearColor>>& Out) const;
	FText Hint() const;

	/** Prueba por consola: ejercita las herramientas sin raton. Devuelve lo que ha pasado. */
	FString TestCommand(const TArray<FString>& Args);

private:
	enum class EColorMode : uint8 { Kind, Speed, Faults };
	using FItem = TSharedPtr<int32>;
	struct FUndo { int32 Lane; FTrafficLaneInfo Info; };

	// ---- Lectura y dibujo ----
	void Redraw();
	void RefreshList();
	void Select(int32 Lane, bool bFocus);
	void FocusLane(int32 Lane) const;
	void ViewFromAbove() const;
	UWorld* TargetWorld() const;
	FLinearColor LaneColor(const FTrafficLaneInfo& L) const;
	FText Summary() const;
	FText Details() const;
	TSharedRef<ITableRow> MakeRow(FItem Item, const TSharedRef<STableViewBase>& Owner);
	TSharedRef<SWidget> Check(const FText& Label, const FText& Tip, bool* Value);
	TSharedRef<SWidget> ToolButton(ETrafficTool Which, const FText& Label, const FText& Tip);
	void OnWorldCleanup(UWorld* World, bool bSessionEnded, bool bCleanupResources);
	bool Alive(int32 Lane) const { return Net.Lanes.IsValidIndex(Lane) && !Net.Lanes[Lane].bDeleted; }

	// ---- Edicion ----
	bool CanEdit();
	void SetTool(ETrafficTool InTool);
	void PushUndo(const TArray<int32>& Lanes);
	void Undo();
	void AfterEdit(const FText& Message);
	void SaveEdits();
	void Smooth();
	float FloorZ(const FVector& P, float Default) const;
	bool Ground(const FVector& Origin, const FVector& Direction, FVector& Out) const;
	/** Carril y punto de su linea mas cercanos al raton (en la pantalla). */
	int32 LaneUnder(const FVector& Origin, const FVector& Direction, FVector& OutPoint) const;
	/** Conexion bajo el raton (marca blanca), o INDEX_NONE. */
	bool LinkUnder(const FVector& Origin, const FVector& Direction, int32& OutFrom, int32& OutTo) const;
	FVector LinkMark(int32 From, int32 To) const;
	/** Extremo de carril a menos de MaxCm de P: bStart busca comienzos, si no finales. */
	int32 EndNear(const FVector& P, bool bStart, float MaxCm, int32 Except) const;
	/** Cuanto se mueve cada punto de cada carril al arrastrar el punto Point del carril Lane (1 = lo mismo que el raton). */
	void GatherWeights(int32 Lane, int32 Point, TMap<int32, TArray<float>>& Out) const;
	int32 NearestControl(int32 Lane, const FVector& P) const;
	void MoveBegin(int32 Lane, int32 Point);
	void MoveTo(const FVector& Total);
	void MoveEnd();
	void Connect(int32 From, int32 To);
	void Disconnect(int32 From, int32 To);
	void FinishDrawing();
	void Erase(int32 Lane);

	FTrafficNetworkSnapshot Net;
	TArray<FItem> Items;
	TSharedPtr<SListView<FItem>> List;
	TStrongObjectPtr<ULineBatchComponent> Lines;
	TWeakObjectPtr<UWorld> LinesWorld;
	FDelegateHandle CleanupHandle;
	FString Filter;
	FText Status;
	EColorMode Mode = EColorMode::Kind;
	ETrafficTool Tool = ETrafficTool::Move;

	int32 Selected = INDEX_NONE;
	int32 HoverLane = INDEX_NONE;
	FVector HoverPoint = FVector::ZeroVector;
	int32 HoverFrom = INDEX_NONE;
	int32 HoverTo = INDEX_NONE;
	FVector CursorGround = FVector::ZeroVector;
	bool bCursorOnGround = false;
	TMap<int32, TArray<float>> HoverWeights;

	TArray<TArray<FUndo>> UndoStack;
	bool bSavedSinceUndo = false;

	// Mover
	bool bDragging = false;
	int32 DragLane = INDEX_NONE;
	int32 DragPoint = INDEX_NONE;
	FVector DragGrab = FVector::ZeroVector;
	FVector DragTotal = FVector::ZeroVector;
	TMap<int32, TArray<float>> DragWeights;
	TMap<int32, TArray<FVector>> DragStart;
	TMap<int32, TArray<float>> DragFloor;
	// Conectar
	int32 ConnectFrom = INDEX_NONE;
	// Dibujar
	TArray<FVector> Drawing;

	float SoftRadius = 40.f;
	bool bShow = true;
	bool bLinks = true;
	bool bThrough = false;
	bool bOnlyFaulty = false;
	bool bStickToFloor = true;
	bool bMoveNeighbours = false;
};
