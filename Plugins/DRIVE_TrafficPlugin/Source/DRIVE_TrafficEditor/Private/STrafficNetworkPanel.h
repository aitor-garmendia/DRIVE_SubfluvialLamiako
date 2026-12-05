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

enum class ETrafficTool : uint8 { Edit, Connect, Draw, Erase };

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
	bool Press(const FVector& Origin, const FVector& Direction, bool bDoubleClick, bool bCtrl);
	void Drag(const FVector& Origin, const FVector& Direction, bool bShift);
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
	enum class EPart : uint8 { None, Anchor, In, Out };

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
	float FloorZ(const FVector& P, float Default) const;
	bool Ground(const FVector& Origin, const FVector& Direction, FVector& Out) const;
	/** Carril y punto de su linea mas cercanos al raton (en la pantalla). */
	int32 LaneUnder(const FVector& Origin, const FVector& Direction, FVector& OutPoint) const;
	/** Conexion bajo el raton (marca blanca), o INDEX_NONE. */
	bool LinkUnder(const FVector& Origin, const FVector& Direction, int32& OutFrom, int32& OutTo) const;
	FVector LinkMark(int32 From, int32 To) const;
	/** Extremo de carril a menos de MaxCm de P: bStart busca comienzos, si no finales. */
	int32 EndNear(const FVector& P, bool bStart, float MaxCm, int32 Except) const;
	// Curva del carril elegido
	bool EnsureCurve(int32 Lane);
	/** Rehace un tramo (pegado al suelo) y el carril entero a partir de su curva. */
	void RefreshSegment(int32 Lane, int32 Seg);
	void RebuildLane(int32 Lane);
	void TouchAnchor(int32 Lane, int32 Anchor);
	float HeightOver(int32 Lane) const;
	EPart PartUnder(const FVector& Origin, const FVector& Direction, int32& OutAnchor) const;
	/** Carriles cuya punta coincide con ese extremo: (carril, es su comienzo). */
	void Joined(int32 Lane, bool bEnd, TArray<TPair<int32, bool>>& Out) const;
	void Neighbours(int32 Lane, const FVector& Near, TArray<int32>& Out) const;
	/** Desplaza una punta de un carril, cada vez menos hacia dentro. */
	void ShiftEnd(int32 Lane, bool bStart, const FVector& Delta, float Reach);
	void BeginPart(int32 Lane, int32 Anchor, EPart Part, const FVector& Grab);
	void MovePart(const FVector& Total, bool bShift);
	void EndPart();
	void InsertPoint(int32 Lane, int32 Seg, double T);
	void RemovePoint();
	void SmoothPoint();
	void Refit(float Factor);
	/** RingPoint: sitio del anillo que se ha tocado, si uno de los dos es una glorieta. */
	void Connect(int32 From, int32 To, const FVector& RingPoint);
	/** Ramal nuevo entre un anillo y un carril, saliendo o entrando en curva. */
	void ConnectRing(int32 Ring, int32 Lane, bool bIn, const FVector& RingPoint);
	/** Anillo a menos de MaxCm de P. */
	int32 RingNear(const FVector& P, float MaxCm, FVector& OutPoint) const;
	void Disconnect(int32 From, int32 To);
	enum class EEnd : uint8 { Continue, Merge, Out };
	EEnd EndOf(int32 Lane) const;
	void SetEnd(EEnd End);
	/** Marca o desmarca el carril como "Sin fisica" (los coches van en modo simple por el). */
	void SetNoPhysics(int32 Lane, bool bOn);
	/** Incorporacion a mitad de un carril: por Point. Con hueco, crea el tramo que se le arrima. */
	void ConnectMerge(int32 From, int32 To, const FVector& Point, bool bNewStretch = false);
	/** Arrastrando desde mitad de un carril: es un desvio si el carril ya sigue, o si desde su final no se llega. */
	bool IsDiverge(int32 From, const FVector& FromPoint, int32 To, const FVector& ToPoint) const;
	/** Corta el carril (y los de al lado) en FromPoint y une el corte con To. */
	void Diverge(int32 From, const FVector& FromPoint, int32 To, const FVector& ToPoint);
	/** Carril al lado del final de este, para incorporarse. */
	int32 MergeCandidate(int32 Lane) const;
	/** Tras quitar entradas o incorporar: un cruce al que le queda una entrada ya no cruza nada y sus carriles pasan a normales. */
	void TidyJunctions(const TArray<int32>& InLanes, bool bForce = false);
	/** Los carriles del cruce del carril elegido dejan de ceder el paso. */
	void RemoveJunction();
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
	ETrafficTool Tool = ETrafficTool::Edit;

	int32 Selected = INDEX_NONE;
	int32 HoverLane = INDEX_NONE;
	FVector HoverPoint = FVector::ZeroVector;
	int32 HoverFrom = INDEX_NONE;
	int32 HoverTo = INDEX_NONE;
	FVector CursorGround = FVector::ZeroVector;
	bool bCursorOnGround = false;
	EPart HoverPart = EPart::None;
	int32 HoverAnchor = INDEX_NONE;
	int32 ActiveAnchor = INDEX_NONE;

	TArray<TArray<FUndo>> UndoStack;
	bool bSavedSinceUndo = false;

	// Arrastrar un punto o un tirador
	bool bDragging = false;
	EPart DragPart = EPart::None;
	int32 DragLane = INDEX_NONE;
	int32 DragAnchor = INDEX_NONE;
	FVector DragGrab = FVector::ZeroVector;
	FVector DragTotal = FVector::ZeroVector;
	float FitTolerance = 25.f;
	// Conectar
	int32 ConnectFrom = INDEX_NONE;
	FVector ConnectPoint = FVector::ZeroVector;
	// Dibujar
	TArray<FVector> Drawing;

	bool bShow = true;
	bool bLinks = true;
	bool bThrough = false;
	bool bOnlyFaulty = false;
	bool bStickToFloor = true;
	bool bMoveNeighbours = false;

};
