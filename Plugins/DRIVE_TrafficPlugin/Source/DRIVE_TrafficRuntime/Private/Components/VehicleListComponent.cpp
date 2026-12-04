#include "Components/VehicleListComponent.h"
#include "Objects/SplineRoad.h"
#include "Components/SplineComponent.h"

static float GetOwnerSplineLength(const UActorComponent* Comp)
{
    if (!Comp) return 0.f;

    const ASplineRoad* Road = Cast<ASplineRoad>(Comp->GetOwner());
    if (!Road || !Road->Spline)
    {
        return 0.f;
    }

    return Road->Spline->GetSplineLength();
}

// Sets default values for this component's properties
UVehicleListComponent::UVehicleListComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

// Called when the game starts
void UVehicleListComponent::BeginPlay()
{
	Super::BeginPlay();

	if (UWorld* World = GetWorld())
	{
		const float SafeInterval = FMath::Max(0.01f, UpdateInterval);

		World->GetTimerManager().SetTimer(
			UpdateTimerHandle,
			this,
			&UVehicleListComponent::UpdateAndSort,
			SafeInterval,
			true
		);
	}
}

void UVehicleListComponent::EnsureSorted() const
{
	if (!bOrderDirty)
	{
		return;
	}

	const_cast<UVehicleListComponent*>(this)->UpdateAndSort();
}

void UVehicleListComponent::RegisterVehicle(AActor* Vehicle, float DistanceAlongSpline, float Speedms, float HalfLengthCm, float RearExtraCm)
{
	if (!IsValid(Vehicle) || IndexByVehicle.Contains(Vehicle))
	{
		return;
	}

	FVehicleNode Node;
	Node.Vehicle = Vehicle;
	Node.Distance = DistanceAlongSpline;
	Node.Speed = Speedms;
	Node.HalfLengthCm = HalfLengthCm;
	Node.RearExtraCm = RearExtraCm;

	const int32 Idx = Vehicles.Add(Node);
	IndexByVehicle.Add(Vehicle, Idx);
	bOrderDirty = true;
}

void UVehicleListComponent::UpdateVehicleData(AActor* Vehicle, float DistanceAlongSpline, float Speedms, float HalfLengthCm, float RearExtraCm)
{
	if (!IsValid(Vehicle))
	{
		return;
	}

	if (const int32* FoundIdx = IndexByVehicle.Find(Vehicle))
	{
		FVehicleNode& Node = Vehicles[*FoundIdx];
		Node.Distance = DistanceAlongSpline;
		Node.Speed = Speedms;
		Node.HalfLengthCm = HalfLengthCm;
		Node.RearExtraCm = RearExtraCm;
		bOrderDirty = true;
	}
}

void UVehicleListComponent::UpdateAndSort()
{
	Vehicles.RemoveAll([](const FVehicleNode& Node)
	{
		return !Node.Vehicle.IsValid();
	});

	Vehicles.StableSort([](const FVehicleNode& A, const FVehicleNode& B)
	{
		return A.Distance < B.Distance;
	});

	IndexByVehicle.Empty();
	for (int32 i = 0; i < Vehicles.Num(); ++i)
	{
		if (Vehicles[i].Vehicle.IsValid())
		{
			IndexByVehicle.Add(Vehicles[i].Vehicle.Get(), i);
		}
	}

	bOrderDirty = false;

	if (GEngine && bDebugList)
	{
		FString DebugMsg = TEXT("=== Vehicle Order ===");
		for (int32 i = 0; i < Vehicles.Num(); ++i)
		{
			const FString Name = Vehicles[i].Vehicle.IsValid() ? Vehicles[i].Vehicle->GetName() : TEXT("Invalid");
			DebugMsg += FString::Printf(
				TEXT("%d) %s | Dist=%.1f | Speed=%.1f"),
				i,
				*Name,
				Vehicles[i].Distance,
				Vehicles[i].Speed);
		}

		GEngine->AddOnScreenDebugMessage(
			(uint64)this,
			UpdateInterval,
			FColor::Green,
			DebugMsg);
	}
}

AActor* UVehicleListComponent::GetLeader(AActor* Vehicle) const
{
	EnsureSorted();

	const int32* IdxPtr = IndexByVehicle.Find(Vehicle);
	if (!IdxPtr || Vehicles.Num() < 2)
	{
		return nullptr;
	}

	const int32 MyIdx = *IdxPtr;

	if (!Vehicles.IsValidIndex(MyIdx))
	{
		return nullptr;
	}

	if (!bLoopLane)
	{
		const int32 LeaderIdx = MyIdx + 1;
		if (Vehicles.IsValidIndex(LeaderIdx) && Vehicles[LeaderIdx].Vehicle.IsValid())
		{
			return Vehicles[LeaderIdx].Vehicle.Get();
		}
		return nullptr;
	}

	const int32 N = Vehicles.Num();
	for (int32 Step = 1; Step < N; ++Step)
	{
		const int32 LeaderIdx = (MyIdx + Step) % N;
		if (Vehicles.IsValidIndex(LeaderIdx) && Vehicles[LeaderIdx].Vehicle.IsValid())
		{
			return Vehicles[LeaderIdx].Vehicle.Get();
		}
	}

	return nullptr;
}

/*bool UVehicleListComponent::GetLeaderData(AActor* Vehicle, AActor*&OutLeader, float& OutLeaderDist, float& OutLeaderSpeedMS) const
{
	EnsureSorted();

	OutLeader = nullptr;
	OutLeaderDist = 0.f;
	OutLeaderSpeedMS = 0.f;

	if (Vehicles.Num() < 2 || !Vehicle)
	{
		return false;
	}

	const int32* IndexPtr = IndexByVehicle.Find(Vehicle);
	if (!IndexPtr)
	{
		return false;
	}

	const int32 Index = *IndexPtr;
	const int32 LeaderIndex = Index + 1;

	if (LeaderIndex >= Vehicles.Num())
	{
		return false;
	}

	const FVehicleNode& LeaderNode = Vehicles[LeaderIndex];
	if (!LeaderNode.Vehicle.IsValid())
	{
		return false;
	}

	OutLeader = LeaderNode.Vehicle.Get();
	OutLeaderDist = LeaderNode.Distance;
	OutLeaderSpeedMS = LeaderNode.Speed;
	return true;
}*/

bool UVehicleListComponent::GetLeaderData(
	AActor* Vehicle,
	AActor*& OutLeader,
	float& OutLeaderDist,
	float& OutLeaderSpeedMS) const
{
	EnsureSorted();

	OutLeader = nullptr;
	OutLeaderDist = 0.f;
	OutLeaderSpeedMS = 0.f;

	if (Vehicles.Num() < 2 || !Vehicle)
	{
		return false;
	}

	const int32* IndexPtr = IndexByVehicle.Find(Vehicle);
	if (!IndexPtr)
	{
		return false;
	}

	const int32 Index = *IndexPtr;
	if (!Vehicles.IsValidIndex(Index))
	{
		return false;
	}

	int32 LeaderIndex = Index + 1;

	if (LeaderIndex >= Vehicles.Num())
	{
		if (!bLoopLane)
		{
			return false;
		}

		LeaderIndex = 0;
	}

	if (!Vehicles.IsValidIndex(LeaderIndex))
	{
		return false;
	}

	const FVehicleNode& LeaderNode = Vehicles[LeaderIndex];

	if (!LeaderNode.Vehicle.IsValid())
	{
		return false;
	}

	OutLeader = LeaderNode.Vehicle.Get();
	OutLeaderDist = LeaderNode.Distance;
	OutLeaderSpeedMS = LeaderNode.Speed;

	return true;
}

void UVehicleListComponent::UnregisterVehicle(AActor* Vehicle)
{
	if (!IsValid(Vehicle))
	{
		return;
	}

	int32* IdxPtr = IndexByVehicle.Find(Vehicle);
	if (!IdxPtr)
	{
		return;
	}

	const int32 RemoveIdx = *IdxPtr;
	Vehicles.RemoveAt(RemoveIdx);
	IndexByVehicle.Remove(Vehicle);
	bOrderDirty = true;
	UpdateAndSort();
}

bool UVehicleListComponent::GetDistanceOf(AActor* Vehicle, float& OutDistanceAlongSpline) const
{
	EnsureSorted();

	OutDistanceAlongSpline = 0.f;
	if (!Vehicle)
	{
		return false;
	}

	const int32* IdxPtr = IndexByVehicle.Find(Vehicle);
	if (!IdxPtr)
	{
		return false;
	}

	const int32 Idx = *IdxPtr;
	if (!Vehicles.IsValidIndex(Idx))
	{
		return false;
	}

	OutDistanceAlongSpline = Vehicles[Idx].Distance;
	return true;
}

void UVehicleListComponent::GetNeighborsByDistance(float DistanceAlongSpline, AActor*& OutPred, AActor*& OutSucc) const
{
	EnsureSorted();

	OutPred = nullptr;
	OutSucc = nullptr;

	const int32 N = Vehicles.Num();
	if (N <= 0)
	{
		return;
	}

	const float LaneLen = GetOwnerSplineLength(this);
	if (LaneLen <= KINDA_SMALL_NUMBER)
	{
		return;
	}

	float BestFrontDelta = BIG_NUMBER;
	float BestBackDelta = BIG_NUMBER;

	for (const FVehicleNode& Node : Vehicles)
	{
		if (!Node.Vehicle.IsValid())
		{
			continue;
		}

		const float OtherS = Node.Distance;
		const float Delta = OtherS - DistanceAlongSpline;

		if (!bLoopLane)
		{
			if (Delta > 1.f && Delta < BestFrontDelta)
			{
				BestFrontDelta = Delta;
				OutSucc = Node.Vehicle.Get();
			}

			if (Delta < -1.f)
			{
				const float BackDelta = -Delta;
				if (BackDelta < BestBackDelta)
				{
					BestBackDelta = BackDelta;
					OutPred = Node.Vehicle.Get();
				}
			}
		}
		else
		{
			float FrontDelta = OtherS - DistanceAlongSpline;
			if (FrontDelta < 0.f)
			{
				FrontDelta += LaneLen;
			}

			float BackDelta = DistanceAlongSpline - OtherS;
			if (BackDelta < 0.f)
			{
				BackDelta += LaneLen;
			}

			if (FrontDelta > 1.f && FrontDelta < BestFrontDelta)
			{
				BestFrontDelta = FrontDelta;
				OutSucc = Node.Vehicle.Get();
			}

			if (BackDelta > 1.f && BackDelta < BestBackDelta)
			{
				BestBackDelta = BackDelta;
				OutPred = Node.Vehicle.Get();
			}
		}
	}
}

// Limpieza del timer al destruir el componente
void UVehicleListComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(UpdateTimerHandle);
	}

	Super::EndPlay(EndPlayReason);
}

bool UVehicleListComponent::GetVehicleBounds(AActor* Vehicle, float& OutRearS, float& OutFrontS) const
{
	EnsureSorted();

	OutRearS = 0.f;
	OutFrontS = 0.f;

	if (!IsValid(Vehicle))
	{
		return false;
	}

	for (const FVehicleNode& Entry : Vehicles)
	{
		if (Entry.Vehicle.IsValid() && Entry.Vehicle.Get() == Vehicle)
		{
			OutRearS = Entry.Distance - Entry.HalfLengthCm - Entry.RearExtraCm;
			OutFrontS = Entry.Distance + Entry.HalfLengthCm;
			return true;
		}
	}

	return false;
}

int32 UVehicleListComponent::GetVehicleCount() const
{
	EnsureSorted();

	int32 Count = 0;

	for (const FVehicleNode& Node : Vehicles)
	{
		if (Node.Vehicle.IsValid())
		{
			Count++;
		}
	}

	return Count;
}

float UVehicleListComponent::GetAverageSpeedMs() const
{
	EnsureSorted();

	if (Vehicles.Num() == 0)
	{
		return 0.f;
	}

	float SumSpeed = 0.f;
	int32 ValidSamples = 0;

	for (const FVehicleNode& Node : Vehicles)
	{
		if (!Node.Vehicle.IsValid())
		{
			continue;
		}

		SumSpeed += Node.Speed;
		ValidSamples++;
	}

	if (ValidSamples <= 0)
	{
		return 0.f;
	}

	return SumSpeed / static_cast<float>(ValidSamples);
}