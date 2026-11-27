#include "Objects/TrafficTunnelZone.h"
#include "Objects/SplineRoad.h"
#include "Components/BoxComponent.h"
#include "Components/SplineComponent.h"
#include "EngineUtils.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficTunnel, Log, All);

namespace
{
	TArray<TWeakObjectPtr<ATrafficTunnelZone>> GTrafficTunnelZones;
}

ATrafficTunnelZone::ATrafficTunnelZone()
{
	PrimaryActorTick.bCanEverTick = false;
	Box = CreateDefaultSubobject<UBoxComponent>(TEXT("Box"));
	Box->SetBoxExtent(FVector(5000.f, 1000.f, 600.f));
	Box->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Box->SetGenerateOverlapEvents(false);
	Box->ShapeColor = FColor(255, 160, 0);
	RootComponent = Box;
}

bool ATrafficTunnelZone::ContainsPoint(const FVector& P) const
{
	if (!Box)
	{
		return false;
	}
	const FVector L = Box->GetComponentTransform().InverseTransformPosition(P);
	const FVector E = Box->GetUnscaledBoxExtent();
	return FMath::Abs(L.X) <= E.X && FMath::Abs(L.Y) <= E.Y && FMath::Abs(L.Z) <= E.Z;
}

int32 ATrafficTunnelZone::MarkLanes()
{
	UWorld* W = GetWorld();
	if (!W || !Box)
	{
		return 0;
	}
	const FBox ZoneBounds = Box->Bounds.GetBox();
	const float Step = FMath::Max(50.f, SampleStepCm);
	int32 NumRanges = 0;
	int32 NumLanes = 0;
	for (TActorIterator<ASplineRoad> It(W); It; ++It)
	{
		ASplineRoad* Lane = *It;
		USplineComponent* Sp = Lane ? Lane->Spline : nullptr;
		if (!Sp || !Sp->Bounds.GetBox().Intersect(ZoneBounds))
		{
			continue;
		}
		const float Len = Sp->GetSplineLength();
		float RangeStart = -1.f;
		bool bAny = false;
		for (float S = 0.f; ; S += Step)
		{
			const float SS = FMath::Min(S, Len);
			const bool bIn = ContainsPoint(Sp->GetLocationAtDistanceAlongSpline(SS, ESplineCoordinateSpace::World));
			if (bIn && RangeStart < 0.f)
			{
				RangeStart = SS;
			}
			const bool bEnd = SS >= Len;
			if ((!bIn || bEnd) && RangeStart >= 0.f)
			{
				// Al salir, el borde real esta entre la muestra anterior y esta.
				Lane->AddTunnelRange(RangeStart, bIn ? SS : FMath::Max(RangeStart, SS - Step * 0.5f));
				RangeStart = -1.f;
				++NumRanges;
				bAny = true;
			}
			if (bEnd)
			{
				break;
			}
		}
		NumLanes += bAny ? 1 : 0;
	}
	UE_LOG(LogTrafficTunnel, Log, TEXT("TUNEL %s: %d tramos marcados en %d carriles"), *GetActorNameOrLabel(), NumRanges, NumLanes);
	return NumRanges;
}

bool ATrafficTunnelZone::IsPointInAnyTunnel(const UWorld* World, const FVector& P, bool bOnlyReverb)
{
	for (const TWeakObjectPtr<ATrafficTunnelZone>& Z : GTrafficTunnelZones)
	{
		const ATrafficTunnelZone* Zone = Z.Get();
		if (Zone && Zone->GetWorld() == World && (!bOnlyReverb || Zone->bReverb) && Zone->ContainsPoint(P))
		{
			return true;
		}
	}
	return false;
}

void ATrafficTunnelZone::BeginPlay()
{
	Super::BeginPlay();
	GTrafficTunnelZones.RemoveAll([](const TWeakObjectPtr<ATrafficTunnelZone>& Z) { return !Z.IsValid(); });
	GTrafficTunnelZones.AddUnique(this);
	MarkLanes();
}

void ATrafficTunnelZone::EndPlay(const EEndPlayReason::Type Reason)
{
	GTrafficTunnelZones.Remove(this);
	Super::EndPlay(Reason);
}
