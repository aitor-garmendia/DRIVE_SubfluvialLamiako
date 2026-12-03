// Copia de la red de carriles (trayectorias, conexiones y fallos) que se ve y se edita en el modo Trafico.
// Los actores solo se tocan al guardar.
#pragma once

#include "CoreMinimal.h"
#include "TrafficLaneCurve.h"
#include "Engine/World.h"
#include "UObject/StrongObjectPtr.h"

class ASplineRoad;

enum class ETrafficLaneKind : uint8 { Normal, Merge, Approach, RoundaboutRing, RoundaboutLink, OpenEnd };

struct FTrafficLaneInfo
{
	FString Name;
	/** Linea dibujada. */
	TArray<FVector> Points;
	/** Puntos de la spline, los que se guardan. */
	TArray<FVector> Control;
	/** Curva para editar (vacia hasta que se elige el carril): anclajes con tiradores y los puntos que hay entre ellos. */
	TArray<FTrafficAnchor> Anchors;
	TArray<TArray<FVector>> Inner;
	float LengthCm = 0.f;
	float LimitKmh = 50.f;
	ETrafficLaneKind Kind = ETrafficLaneKind::Normal;
	TArray<int32> Next;
	TArray<int32> Prev;
	int32 Left = INDEX_NONE;
	int32 Right = INDEX_NONE;
	int32 MergeTarget = INDEX_NONE;
	/** Anillo de glorieta en el que entra (su final) o del que sale (su comienzo). */
	int32 RingIn = INDEX_NONE;
	int32 RingOut = INDEX_NONE;
	/** En un anillo interior: el exterior, que es el que tiene las salidas. */
	int32 OuterRing = INDEX_NONE;
	/** Entrada de un cruce con control de paso. */
	bool bIntersectionEntry = false;
	FString Rule;
	TArray<FString> Faults;
	TWeakObjectPtr<ASplineRoad> Actor;
	bool bClosed = false;
	bool bOpenEnd = false;
	bool bEmptyLink = false;
	bool bDeleted = false;
	// Cambios sin guardar
	bool bEdited = false;
	bool bLinksEdited = false;
	bool bPropsEdited = false;
	bool bRingEdited = false;

	FVector Mid() const { return Points.Num() ? Points[Points.Num() / 2] : FVector::ZeroVector; }
	FVector Start() const { return Control.Num() ? Control[0] : FVector::ZeroVector; }
	FVector End() const { return Control.Num() ? Control.Last() : FVector::ZeroVector; }
	bool IsRing() const { return Kind == ETrafficLaneKind::RoundaboutRing; }
	bool AnyEdit() const { return bEdited || bLinksEdited || bPropsEdited || bRingEdited; }
	void ClearEdits() { bEdited = bLinksEdited = bPropsEdited = bRingEdited = false; }
	void DropCurve() { Anchors.Reset(); Inner.Reset(); }
	void MarkAll() { bEdited = bLinksEdited = bPropsEdited = bRingEdited = true; }
};

struct FTrafficNetworkSnapshot
{
	TArray<FTrafficLaneInfo> Lanes;
	FString Source;
	FString Package;
	/** Mapa leido sin abrir: se conserva mientras dura el modo para poder guardar. */
	TStrongObjectPtr<UWorld> Held;
	int32 NumLinks = 0;
	int32 NumFaulty = 0;
	int32 NumLanes = 0;

	/** Lee los carriles de un mundo abierto (editor o partida). */
	bool ReadWorld(UWorld* World);
	/** Lee los carriles de un mapa de trafico sin abrirlo ni anadirlo al nivel actual. */
	bool ReadPackage(const FString& MapPackage);

	/** Recalcula la linea dibujada de un carril a partir de sus puntos de control. */
	static void Resample(FTrafficLaneInfo& Lane);
	/** Vuelve a calcular de donde se llega a cada carril y los fallos (tras editar). */
	void Recheck();
	/** Carril nuevo con esos puntos. Devuelve su indice. */
	int32 AddLane(const TArray<FVector>& Control, float LimitKmh);
	/** Punto del anillo mas cercano a P y su distancia a lo largo del anillo. */
	FVector NearestOnLane(int32 Lane, const FVector& P, float* OutS = nullptr) const;
	/** Punto y direccion de un carril (cerrado o no) a S cm de su comienzo. */
	void AtDistance(int32 Lane, float S, FVector& OutP, FVector& OutDir) const;
	bool HasUnsaved() const;
	/** Lleva los cambios a los actores y guarda el mapa de trafico, con copia del anterior. OutError vacio si va bien. */
	bool Save(FString& OutError);

private:
	void Build(const TArray<ASplineRoad*>& Roads);
	void FindFaults();
	bool WriteSidecar() const;
	ASplineRoad* CreateActor(FTrafficLaneInfo& Lane);
	TWeakObjectPtr<UWorld> SourceWorld;
	/** Todo lo cambiado desde que se leyo (para el fichero de ediciones). */
	TSet<FString> TouchedPts, TouchedLinks, TouchedProps, TouchedRings, TouchedRoutes, Created, Deleted;
};
