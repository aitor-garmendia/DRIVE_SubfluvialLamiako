// Curva de un carril como cadena de Beziers cubicas: pocos puntos con sus dos tiradores en lugar de un punto cada 4 m.
#pragma once

#include "CoreMinimal.h"

struct FTrafficAnchor
{
	FVector P = FVector::ZeroVector;
	/** Tiradores, respecto a P. In mira hacia atras y Out hacia delante. */
	FVector In = FVector::ZeroVector;
	FVector Out = FVector::ZeroVector;
	/** Quiebro: los dos tiradores van por libre. */
	bool bCorner = false;
};

namespace TrafficCurve
{
	/** Ajusta la curva a los puntos con un error maximo de TolCm. Inner[i]: puntos originales entre los anclajes i e i+1. */
	void Fit(const TArray<FVector>& Points, float TolCm, TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner);

	FVector Eval(const FTrafficAnchor& A, const FTrafficAnchor& B, double T);

	/** Puntos interiores del tramo, uno cada StepCm. */
	void Sample(const FTrafficAnchor& A, const FTrafficAnchor& B, float StepCm, TArray<FVector>& Out);

	/** Todos los puntos seguidos: anclajes e interiores. */
	void Flatten(const TArray<FTrafficAnchor>& Anchors, const TArray<TArray<FVector>>& Inner, TArray<FVector>& Out);

	/** Parte el tramo Seg en T sin cambiar la forma. Devuelve el anclaje nuevo. */
	int32 Insert(TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner, int32 Seg, double T);

	/** Quita el anclaje i (no los extremos). */
	bool Remove(TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner, int32 i);

	/** Pone los tiradores de un anclaje para que la curva pase suave. */
	void AutoTangent(TArray<FTrafficAnchor>& Anchors, int32 i);

	/** Punto de la curva mas cercano a P: tramo y T. */
	void Closest(const TArray<FTrafficAnchor>& Anchors, const FVector& P, int32& OutSeg, double& OutT);
}
