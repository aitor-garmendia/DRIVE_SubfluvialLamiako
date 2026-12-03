#include "TrafficLaneCurve.h"

namespace
{
	struct FCubic { FVector B[4]; };

	FVector Bezier(const FCubic& C, double T)
	{
		const double U = 1.0 - T;
		return C.B[0] * (U * U * U) + C.B[1] * (3.0 * U * U * T) + C.B[2] * (3.0 * U * T * T) + C.B[3] * (T * T * T);
	}

	/** Cubica de minimos cuadrados con los extremos y las direcciones dadas (Schneider, 1990). */
	FCubic Generate(const TArray<FVector>& P, int32 First, int32 Last, const TArray<double>& U, const FVector& T1, const FVector& T2)
	{
		FCubic C;
		C.B[0] = P[First];
		C.B[3] = P[Last];
		double M[2][2] = { { 0.0, 0.0 }, { 0.0, 0.0 } };
		double X[2] = { 0.0, 0.0 };
		for (int32 i = First; i <= Last; ++i)
		{
			const double t = U[i - First], s = 1.0 - t;
			const double b0 = s * s * s, b1 = 3.0 * s * s * t, b2 = 3.0 * s * t * t, b3 = t * t * t;
			const FVector A1 = T1 * b1, A2 = T2 * b2;
			M[0][0] += FVector::DotProduct(A1, A1);
			M[0][1] += FVector::DotProduct(A1, A2);
			M[1][1] += FVector::DotProduct(A2, A2);
			const FVector D = P[i] - (C.B[0] * (b0 + b1) + C.B[3] * (b2 + b3));
			X[0] += FVector::DotProduct(A1, D);
			X[1] += FVector::DotProduct(A2, D);
		}
		M[1][0] = M[0][1];
		const double Det = M[0][0] * M[1][1] - M[1][0] * M[0][1];
		const double Chord = FVector::Dist(C.B[0], C.B[3]);
		double L = 0.0, R = 0.0;
		if (FMath::Abs(Det) > 1e-9)
		{
			L = (X[0] * M[1][1] - X[1] * M[0][1]) / Det;
			R = (M[0][0] * X[1] - M[1][0] * X[0]) / Det;
		}
		const double Eps = 1e-4 * Chord;
		if (L < Eps || R < Eps || L > Chord * 2.0 || R > Chord * 2.0)
		{
			L = R = Chord / 3.0;
		}
		C.B[1] = C.B[0] + T1 * L;
		C.B[2] = C.B[3] + T2 * R;
		return C;
	}

	double MaxError(const TArray<FVector>& P, int32 First, int32 Last, const FCubic& C, const TArray<double>& U, int32& Split)
	{
		double Max = 0.0;
		Split = (First + Last) / 2;
		for (int32 i = First + 1; i < Last; ++i)
		{
			const double D = FVector::DistSquared(Bezier(C, U[i - First]), P[i]);
			if (D > Max)
			{
				Max = D;
				Split = i;
			}
		}
		return FMath::Sqrt(Max);
	}

	void Reparam(const TArray<FVector>& P, int32 First, int32 Last, const FCubic& C, TArray<double>& U)
	{
		FVector D1[3], D2[2];
		for (int32 i = 0; i < 3; ++i) { D1[i] = (C.B[i + 1] - C.B[i]) * 3.0; }
		for (int32 i = 0; i < 2; ++i) { D2[i] = (D1[i + 1] - D1[i]) * 2.0; }
		for (int32 i = First; i <= Last; ++i)
		{
			const double t = U[i - First], s = 1.0 - t;
			const FVector Q = Bezier(C, t);
			const FVector Q1 = D1[0] * (s * s) + D1[1] * (2.0 * s * t) + D1[2] * (t * t);
			const FVector Q2 = D2[0] * s + D2[1] * t;
			const double Num = FVector::DotProduct(Q - P[i], Q1);
			const double Den = FVector::DotProduct(Q1, Q1) + FVector::DotProduct(Q - P[i], Q2);
			if (FMath::Abs(Den) > 1e-9)
			{
				U[i - First] = FMath::Clamp(t - Num / Den, 0.0, 1.0);
			}
		}
	}

	void FitRange(const TArray<FVector>& P, int32 First, int32 Last, const FVector& T1, const FVector& T2, double Tol, TArray<TPair<int32, FCubic>>& Out)
	{
		if (Last - First == 1)
		{
			const double D = FVector::Dist(P[First], P[Last]) / 3.0;
			FCubic C;
			C.B[0] = P[First];
			C.B[1] = P[First] + T1 * D;
			C.B[2] = P[Last] + T2 * D;
			C.B[3] = P[Last];
			Out.Emplace(Last, C);
			return;
		}
		TArray<double> U;
		U.Add(0.0);
		for (int32 i = First + 1; i <= Last; ++i) { U.Add(U.Last() + FVector::Dist(P[i], P[i - 1])); }
		const double Total = FMath::Max(1e-6, U.Last());
		for (double& u : U) { u /= Total; }
		int32 Split = 0;
		FCubic C = Generate(P, First, Last, U, T1, T2);
		double Err = MaxError(P, First, Last, C, U, Split);
		for (int32 k = 0; k < 5 && Err > Tol; ++k)
		{
			Reparam(P, First, Last, C, U);
			C = Generate(P, First, Last, U, T1, T2);
			Err = MaxError(P, First, Last, C, U, Split);
		}
		if (Err <= Tol)
		{
			Out.Emplace(Last, C);
			return;
		}
		Split = FMath::Clamp(Split, First + 1, Last - 1);
		FVector TC = (P[Split - 1] - P[Split + 1]).GetSafeNormal();
		if (TC.IsNearlyZero()) { TC = (P[Split - 1] - P[Split]).GetSafeNormal(); }
		FitRange(P, First, Split, T1, TC, Tol, Out);
		FitRange(P, Split, Last, -TC, T2, Tol, Out);
	}
}

void TrafficCurve::Fit(const TArray<FVector>& Points, float TolCm, TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner)
{
	Anchors.Reset();
	Inner.Reset();
	const int32 N = Points.Num();
	if (N < 2)
	{
		return;
	}
	// Quiebros de verdad (mas de 12 grados en un punto): se respetan como esquina, para verlos y poder alisarlos.
	TArray<int32> Corners = { 0 };
	for (int32 i = 1; i + 1 < N; ++i)
	{
		const FVector A = (Points[i] - Points[i - 1]).GetSafeNormal2D(), B = (Points[i + 1] - Points[i]).GetSafeNormal2D();
		if (FVector::DotProduct(A, B) < FMath::Cos(FMath::DegreesToRadians(12.0)))
		{
			Corners.Add(i);
		}
	}
	Corners.Add(N - 1);
	FTrafficAnchor First;
	First.P = Points[0];
	Anchors.Add(First);
	int32 LastIndex = 0;
	for (int32 c = 1; c < Corners.Num(); ++c)
	{
		const int32 A = Corners[c - 1], B = Corners[c];
		TArray<TPair<int32, FCubic>> Out;
		FitRange(Points, A, B, (Points[A + 1] - Points[A]).GetSafeNormal(), (Points[B - 1] - Points[B]).GetSafeNormal(), FMath::Max(1.f, TolCm), Out);
		for (int32 k = 0; k < Out.Num(); ++k)
		{
			const FCubic& C = Out[k].Value;
			Anchors.Last().Out = C.B[1] - C.B[0];
			FTrafficAnchor Next;
			Next.P = C.B[3];
			Next.In = C.B[2] - C.B[3];
			Next.bCorner = k == Out.Num() - 1 && c + 1 < Corners.Num();
			TArray<FVector>& In = Inner.AddDefaulted_GetRef();
			for (int32 i = LastIndex + 1; i < Out[k].Key; ++i) { In.Add(Points[i]); }
			LastIndex = Out[k].Key;
			Anchors.Add(Next);
		}
	}
	// Los extremos llevan el tirador que les falta en la misma direccion.
	Anchors[0].In = -Anchors[0].Out;
	Anchors.Last().Out = -Anchors.Last().In;
}

FVector TrafficCurve::Eval(const FTrafficAnchor& A, const FTrafficAnchor& B, double T)
{
	FCubic C;
	C.B[0] = A.P;
	C.B[1] = A.P + A.Out;
	C.B[2] = B.P + B.In;
	C.B[3] = B.P;
	return Bezier(C, T);
}

void TrafficCurve::Sample(const FTrafficAnchor& A, const FTrafficAnchor& B, float StepCm, TArray<FVector>& Out)
{
	Out.Reset();
	// Puntos a distancias iguales: se recorre la curva en pasos finos.
	constexpr int32 Fine = 64;
	TArray<FVector, TInlineAllocator<Fine + 1>> P;
	TArray<double, TInlineAllocator<Fine + 1>> S;
	for (int32 i = 0; i <= Fine; ++i)
	{
		P.Add(Eval(A, B, (double)i / Fine));
		S.Add(i == 0 ? 0.0 : S.Last() + FVector::Dist(P[i], P[i - 1]));
	}
	const double Len = S.Last();
	const int32 N = FMath::Clamp(FMath::RoundToInt(Len / FMath::Max(50.f, StepCm)), 1, 400);
	int32 k = 0;
	for (int32 i = 1; i < N; ++i)
	{
		const double Want = Len * i / N;
		while (k < Fine - 1 && S[k + 1] < Want) { ++k; }
		const double F = (Want - S[k]) / FMath::Max(1e-6, S[k + 1] - S[k]);
		Out.Add(Eval(A, B, (k + F) / Fine));
	}
}

void TrafficCurve::Flatten(const TArray<FTrafficAnchor>& Anchors, const TArray<TArray<FVector>>& Inner, TArray<FVector>& Out)
{
	Out.Reset();
	for (int32 i = 0; i < Anchors.Num(); ++i)
	{
		Out.Add(Anchors[i].P);
		if (Inner.IsValidIndex(i) && i + 1 < Anchors.Num())
		{
			Out.Append(Inner[i]);
		}
	}
}

int32 TrafficCurve::Insert(TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner, int32 Seg, double T)
{
	if (!Anchors.IsValidIndex(Seg + 1) || !Inner.IsValidIndex(Seg))
	{
		return INDEX_NONE;
	}
	T = FMath::Clamp(T, 0.02, 0.98);
	FTrafficAnchor& A = Anchors[Seg];
	FTrafficAnchor& B = Anchors[Seg + 1];
	// De Casteljau
	const FVector P0 = A.P, P1 = A.P + A.Out, P2 = B.P + B.In, P3 = B.P;
	const FVector Q0 = FMath::Lerp(P0, P1, T), Q1 = FMath::Lerp(P1, P2, T), Q2 = FMath::Lerp(P2, P3, T);
	const FVector R0 = FMath::Lerp(Q0, Q1, T), R1 = FMath::Lerp(Q1, Q2, T);
	const FVector X = FMath::Lerp(R0, R1, T);
	FTrafficAnchor New;
	New.P = X;
	New.In = R0 - X;
	New.Out = R1 - X;
	A.Out = Q0 - P0;
	B.In = Q2 - P3;
	// Los puntos originales se reparten por el lado que les toca.
	TArray<FVector> Left, Right;
	const FVector Dir = (R1 - R0).GetSafeNormal();
	for (const FVector& P : Inner[Seg])
	{
		const double D = FVector::DotProduct(P - X, Dir);
		if (D < -100.0) { Left.Add(P); }
		else if (D > 100.0) { Right.Add(P); }
	}
	Anchors.Insert(New, Seg + 1);
	Inner[Seg] = MoveTemp(Left);
	Inner.Insert(MoveTemp(Right), Seg + 1);
	return Seg + 1;
}

bool TrafficCurve::Remove(TArray<FTrafficAnchor>& Anchors, TArray<TArray<FVector>>& Inner, int32 i)
{
	if (i <= 0 || i >= Anchors.Num() - 1 || !Inner.IsValidIndex(i))
	{
		return false;
	}
	// Los tiradores vecinos conservan su direccion y se alargan para cubrir el hueco.
	FTrafficAnchor& A = Anchors[i - 1];
	FTrafficAnchor& B = Anchors[i + 1];
	const double L1 = FVector::Dist(A.P, Anchors[i].P), L2 = FVector::Dist(Anchors[i].P, B.P), L = L1 + L2;
	A.Out = A.Out.GetSafeNormal() * FMath::Max(A.Out.Size() * L / FMath::Max(1.0, L1), L * 0.2);
	B.In = B.In.GetSafeNormal() * FMath::Max(B.In.Size() * L / FMath::Max(1.0, L2), L * 0.2);
	A.Out = A.Out.GetClampedToMaxSize(L * 0.6);
	B.In = B.In.GetClampedToMaxSize(L * 0.6);
	Anchors.RemoveAt(i);
	Inner.RemoveAt(i);
	Inner[i - 1].Reset();
	return true;
}

void TrafficCurve::AutoTangent(TArray<FTrafficAnchor>& Anchors, int32 i)
{
	if (!Anchors.IsValidIndex(i) || Anchors.Num() < 2)
	{
		return;
	}
	FTrafficAnchor& X = Anchors[i];
	const bool bPrev = i > 0, bNext = i + 1 < Anchors.Num();
	const double L1 = bPrev ? FVector::Dist(X.P, Anchors[i - 1].P) : 0.0, L2 = bNext ? FVector::Dist(X.P, Anchors[i + 1].P) : 0.0;
	FVector Dir;
	if (bPrev && bNext)
	{
		// Perpendicular a la bisectriz, con el lado corto mandando mas: no hace bucles con tramos desiguales.
		const FVector A = (X.P - Anchors[i - 1].P).GetSafeNormal(), B = (Anchors[i + 1].P - X.P).GetSafeNormal();
		Dir = (A * L2 + B * L1).GetSafeNormal();
	}
	else
	{
		// En un extremo, hacia donde apunta el tirador vecino.
		Dir = bNext ? (Anchors[i + 1].P + Anchors[i + 1].In - X.P).GetSafeNormal() : (X.P - Anchors[i - 1].P - Anchors[i - 1].Out).GetSafeNormal();
	}
	X.In = -Dir * (bPrev ? L1 / 3.0 : L2 / 3.0);
	X.Out = Dir * (bNext ? L2 / 3.0 : L1 / 3.0);
	X.bCorner = false;
}

void TrafficCurve::Closest(const TArray<FTrafficAnchor>& Anchors, const FVector& P, int32& OutSeg, double& OutT)
{
	OutSeg = 0;
	OutT = 0.0;
	double Best = TNumericLimits<double>::Max();
	for (int32 s = 0; s + 1 < Anchors.Num(); ++s)
	{
		for (int32 i = 0; i <= 64; ++i)
		{
			const double D = FVector::DistSquared(Eval(Anchors[s], Anchors[s + 1], i / 64.0), P);
			if (D < Best)
			{
				Best = D;
				OutSeg = s;
				OutT = i / 64.0;
			}
		}
	}
	if (!Anchors.IsValidIndex(OutSeg + 1))
	{
		return;
	}
	// Afinar: en un tramo de 400 m, 1/64 son 6 m.
	double Step = 1.0 / 64.0;
	for (int32 k = 0; k < 14; ++k)
	{
		Step *= 0.5;
		for (const double T : { OutT - Step, OutT + Step })
		{
			const double U = FMath::Clamp(T, 0.0, 1.0);
			const double D = FVector::DistSquared(Eval(Anchors[OutSeg], Anchors[OutSeg + 1], U), P);
			if (D < Best)
			{
				Best = D;
				OutT = U;
			}
		}
	}
}
