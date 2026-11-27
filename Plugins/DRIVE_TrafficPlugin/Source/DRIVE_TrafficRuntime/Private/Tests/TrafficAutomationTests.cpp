#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Objects/TrafficCar.h"
#include "Objects/SplineRoad.h"
#include "Components/VehicleListComponent.h"
#include "Subsystems/RoadNetworkSubsystem.h"
#include "GameFramework/Actor.h"
#include "Engine/GameInstance.h"

namespace TrafficTestHelpers
{
	static constexpr float HalfLengthCm = 225.f;

	static AActor* MakeTestActor(const TCHAR* Name)
	{
		AActor* Actor = NewObject<AActor>(GetTransientPackage(), FName(Name));
		return Actor;
	}

	static ASplineRoad* MakeTestRoad(const TCHAR* Name)
	{
		ASplineRoad* Road = NewObject<ASplineRoad>(GetTransientPackage(), FName(Name));
		return Road;
	}

	static void RegisterVehicleCompat(UVehicleListComponent* List, AActor* Vehicle, float DistanceAlongSpline, float SpeedMs)
	{
		// Ajustado a tu firma actual de RegisterVehicle con HalfLengthCm
		List->RegisterVehicle(Vehicle, DistanceAlongSpline, SpeedMs, HalfLengthCm);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficLookTimeTest,
	"DRIVE.Traffic.Phase1.LookTimeUsesKmh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficLookTimeTest::RunTest(const FString& Parameters)
{
	const float MinLook = 0.5f;
	const float MaxLook = 2.0f;

	const float T0 = ATrafficCar::ComputeLookTimeFromSpeedKmh(0.f, MinLook, MaxLook);
	const float T60 = ATrafficCar::ComputeLookTimeFromSpeedKmh(60.f, MinLook, MaxLook);
	const float T120 = ATrafficCar::ComputeLookTimeFromSpeedKmh(120.f, MinLook, MaxLook);

	TestEqual(TEXT("0 km/h -> MinLook"), T0, MinLook);
	TestTrue(TEXT("60 km/h is between min and max"), T60 > MinLook && T60 < MaxLook);
	TestEqual(TEXT("120 km/h -> MaxLook"), T120, MaxLook);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficLaneChangeCooldownTest,
	"DRIVE.Traffic.Phase1.LaneChangeCooldown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficLaneChangeCooldownTest::RunTest(const FString& Parameters)
{
	const bool bBlockedByTime = ATrafficCar::IsLaneChangeCooldownSatisfied(
		10.f, 8.f, 4.f, 1000.f, 0.f, 6000.f
	);
	TestFalse(TEXT("Should block if cooldown time not elapsed"), bBlockedByTime);

	const bool bBlockedByDistance = ATrafficCar::IsLaneChangeCooldownSatisfied(
		20.f, 0.f, 4.f, 2000.f, 1000.f, 6000.f
	);
	TestFalse(TEXT("Should block if traveled distance is too short"), bBlockedByDistance);

	const bool bAllowed = ATrafficCar::IsLaneChangeCooldownSatisfied(
		20.f, 0.f, 4.f, 9000.f, 1000.f, 6000.f
	);
	TestTrue(TEXT("Should allow if time and distance are satisfied"), bAllowed);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficIDMFreeRoadTest,
	"DRIVE.Traffic.Phase2.IDM.FreeRoadAccelerates",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficIDMFreeRoadTest::RunTest(const FString& Parameters)
{
	const float CurrentSpeed = 1000.f;   // 10 m/s
	const float DesiredSpeed = 2000.f;   // 20 m/s
	const float Gap = -1.f;              // sin líder
	const float ClosingSpeed = 0.f;
	const float Dt = 0.1f;

	const float NextSpeed = ATrafficCar::ComputeIDMNextSpeedCmps(
		CurrentSpeed,
		DesiredSpeed,
		Gap,
		ClosingSpeed,
		Dt,
		1.4f,
		250.f,
		300.f,
		250.f,
		4.f
	);

	TestTrue(TEXT("Vehicle should accelerate on free road"), NextSpeed > CurrentSpeed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficIDMLeaderCloseTest,
	"DRIVE.Traffic.Phase2.IDM.CloseLeaderSlowsDown",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficIDMLeaderCloseTest::RunTest(const FString& Parameters)
{
	const float CurrentSpeed = 2000.f;   // 20 m/s
	const float DesiredSpeed = 2500.f;   // 25 m/s
	const float Gap = 400.f;             // 4 m
	const float ClosingSpeed = 500.f;    // acercándose 5 m/s
	const float Dt = 0.1f;

	const float NextSpeed = ATrafficCar::ComputeIDMNextSpeedCmps(
		CurrentSpeed,
		DesiredSpeed,
		Gap,
		ClosingSpeed,
		Dt,
		1.4f,
		250.f,
		300.f,
		250.f,
		4.f
	);

	TestTrue(TEXT("Vehicle should slow down with a close leader"), NextSpeed < CurrentSpeed);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficVehicleListSortAndLeaderTest,
	"DRIVE.Traffic.Phase1.VehicleList.SortAndLeader",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficVehicleListSortAndLeaderTest::RunTest(const FString& Parameters)
{
	UVehicleListComponent* List = NewObject<UVehicleListComponent>();
	TestNotNull(TEXT("VehicleListComponent created"), List);

	AActor* CarA = TrafficTestHelpers::MakeTestActor(TEXT("CarA"));
	AActor* CarB = TrafficTestHelpers::MakeTestActor(TEXT("CarB"));
	AActor* CarC = TrafficTestHelpers::MakeTestActor(TEXT("CarC"));

	TrafficTestHelpers::RegisterVehicleCompat(List, CarA, 1000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarC, 3000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarB, 2000.f, 10.f);

	List->UpdateAndSort();

	TestTrue(TEXT("Leader of CarA should be CarB"), List->GetLeader(CarA) == CarB);
	TestTrue(TEXT("Leader of CarB should be CarC"), List->GetLeader(CarB) == CarC);
	TestNull(TEXT("Leader of CarC should be null"), List->GetLeader(CarC));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficVehicleListUnregisterReindexTest,
	"DRIVE.Traffic.Phase2.VehicleList.UnregisterReindexes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficVehicleListUnregisterReindexTest::RunTest(const FString& Parameters)
{
	UVehicleListComponent* List = NewObject<UVehicleListComponent>();
	TestNotNull(TEXT("VehicleListComponent created"), List);

	AActor* CarA = TrafficTestHelpers::MakeTestActor(TEXT("CarA"));
	AActor* CarB = TrafficTestHelpers::MakeTestActor(TEXT("CarB"));
	AActor* CarC = TrafficTestHelpers::MakeTestActor(TEXT("CarC"));

	TrafficTestHelpers::RegisterVehicleCompat(List, CarA, 1000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarB, 2000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarC, 3000.f, 10.f);
	List->UpdateAndSort();

	List->UnregisterVehicle(CarB);
	List->UpdateAndSort();

	float DistanceA = 0.f;
	float DistanceB = 0.f;
	float DistanceC = 0.f;

	TestTrue(TEXT("CarA should still be in list"), List->GetDistanceOf(CarA, DistanceA));
	TestFalse(TEXT("CarB should no longer be in list"), List->GetDistanceOf(CarB, DistanceB));
	TestTrue(TEXT("CarC should still be in list"), List->GetDistanceOf(CarC, DistanceC));

	TestEqual(TEXT("CarA distance preserved"), DistanceA, 1000.f);
	TestEqual(TEXT("CarC distance preserved"), DistanceC, 3000.f);
	TestTrue(TEXT("After removing middle car, leader of CarA should be CarC"), List->GetLeader(CarA) == CarC);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficVehicleListNeighborsByDistanceTest,
	"DRIVE.Traffic.Phase2.VehicleList.NeighborsByDistance",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficVehicleListNeighborsByDistanceTest::RunTest(const FString& Parameters)
{
	UVehicleListComponent* List = NewObject<UVehicleListComponent>();
	TestNotNull(TEXT("VehicleListComponent created"), List);

	AActor* CarA = TrafficTestHelpers::MakeTestActor(TEXT("CarA"));
	AActor* CarB = TrafficTestHelpers::MakeTestActor(TEXT("CarB"));
	AActor* CarC = TrafficTestHelpers::MakeTestActor(TEXT("CarC"));

	TrafficTestHelpers::RegisterVehicleCompat(List, CarA, 1000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarB, 2000.f, 10.f);
	TrafficTestHelpers::RegisterVehicleCompat(List, CarC, 3000.f, 10.f);
	List->UpdateAndSort();

	AActor* Pred = nullptr;
	AActor* Succ = nullptr;

	List->GetNeighborsByDistance(2500.f, Pred, Succ);

	TestTrue(TEXT("Pred at S=2500 should be CarB"), Pred == CarB);
	TestTrue(TEXT("Succ at S=2500 should be CarC"), Succ == CarC);

	Pred = nullptr;
	Succ = nullptr;
	List->GetNeighborsByDistance(500.f, Pred, Succ);

	TestNull(TEXT("At S=500 there should be no predecessor"), Pred);
	TestTrue(TEXT("At S=500 successor should be CarA"), Succ == CarA);

	Pred = nullptr;
	Succ = nullptr;
	List->GetNeighborsByDistance(3500.f, Pred, Succ);

	TestTrue(TEXT("At S=3500 predecessor should be CarC"), Pred == CarC);
	TestNull(TEXT("At S=3500 there should be no successor"), Succ);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficVehicleListTransferBetweenRoadsTest,
	"DRIVE.Traffic.Phase2.NextRoad.VehicleTransferBetweenLists",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficVehicleListTransferBetweenRoadsTest::RunTest(const FString& Parameters)
{
	UVehicleListComponent* SourceList = NewObject<UVehicleListComponent>();
	UVehicleListComponent* TargetList = NewObject<UVehicleListComponent>();

	TestNotNull(TEXT("SourceList created"), SourceList);
	TestNotNull(TEXT("TargetList created"), TargetList);

	AActor* Car = TrafficTestHelpers::MakeTestActor(TEXT("CarTransfer"));
	float Distance = 0.f;

	TrafficTestHelpers::RegisterVehicleCompat(SourceList, Car, 9000.f, 12.f);
	SourceList->UpdateAndSort();

	TestTrue(TEXT("Car initially belongs to source list"), SourceList->GetDistanceOf(Car, Distance));
	TestEqual(TEXT("Initial source distance"), Distance, 9000.f);

	SourceList->UnregisterVehicle(Car);
	TargetList->RegisterVehicle(Car, 50.f, 12.f, TrafficTestHelpers::HalfLengthCm);

	SourceList->UpdateAndSort();
	TargetList->UpdateAndSort();

	TestFalse(TEXT("Car should no longer belong to source list"), SourceList->GetDistanceOf(Car, Distance));
	TestTrue(TEXT("Car should now belong to target list"), TargetList->GetDistanceOf(Car, Distance));
	TestEqual(TEXT("Car should enter target at EntryS"), Distance, 50.f);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficRoadNetworkRegisterLaneAdjacencyTest,
	"DRIVE.Traffic.Phase2.NextRoad.RoadNetworkRegistersAdjacency",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficRoadNetworkRegisterLaneAdjacencyTest::RunTest(const FString& Parameters)
{
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage(), TEXT("TestGameInstance_RegisterAdjacency"));
	TestNotNull(TEXT("GameInstance created"), GI);

	URoadNetworkSubsystem* Net = NewObject<URoadNetworkSubsystem>(GI);
	TestNotNull(TEXT("RoadNetworkSubsystem created"), Net);

	ASplineRoad* RoadA = TrafficTestHelpers::MakeTestRoad(TEXT("RoadA"));
	ASplineRoad* RoadLeft = TrafficTestHelpers::MakeTestRoad(TEXT("RoadLeft"));
	ASplineRoad* RoadRight = TrafficTestHelpers::MakeTestRoad(TEXT("RoadRight"));
	ASplineRoad* RoadNext1 = TrafficTestHelpers::MakeTestRoad(TEXT("RoadNext1"));
	ASplineRoad* RoadNext2 = TrafficTestHelpers::MakeTestRoad(TEXT("RoadNext2"));

	TestNotNull(TEXT("RoadA created"), RoadA);
	TestNotNull(TEXT("RoadLeft created"), RoadLeft);
	TestNotNull(TEXT("RoadRight created"), RoadRight);
	TestNotNull(TEXT("RoadNext1 created"), RoadNext1);
	TestNotNull(TEXT("RoadNext2 created"), RoadNext2);

	TArray<ASplineRoad*> NextRoads;
	NextRoads.Add(RoadNext1);
	NextRoads.Add(RoadNext2);

	Net->RegisterLane(RoadA, RoadLeft, RoadRight, NextRoads);

	const FAdjacency* Adjacency = Net->GetAdjacency(RoadA);
	TestNotNull(TEXT("Adjacency for RoadA should exist"), Adjacency);

	if (!Adjacency)
	{
		return false;
	}

	TestTrue(TEXT("Left adjacency should match"), Adjacency->Left.Get() == RoadLeft);
	TestTrue(TEXT("Right adjacency should match"), Adjacency->Right.Get() == RoadRight);
	TestEqual(TEXT("There should be 2 next roads"), Adjacency->Next.Num(), 2);
	TestTrue(TEXT("Next[0] should be RoadNext1"), Adjacency->Next.IsValidIndex(0) && Adjacency->Next[0].Get() == RoadNext1);
	TestTrue(TEXT("Next[1] should be RoadNext2"), Adjacency->Next.IsValidIndex(1) && Adjacency->Next[1].Get() == RoadNext2);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficRoadNetworkTerminalLaneTest,
	"DRIVE.Traffic.Phase2.NextRoad.TerminalLaneHasNoContinuation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficRoadNetworkTerminalLaneTest::RunTest(const FString& Parameters)
{
	UGameInstance* GI = NewObject<UGameInstance>(GetTransientPackage(), TEXT("TestGameInstance_TerminalLane"));
	TestNotNull(TEXT("GameInstance created"), GI);

	URoadNetworkSubsystem* Net = NewObject<URoadNetworkSubsystem>(GI);
	TestNotNull(TEXT("RoadNetworkSubsystem created"), Net);

	ASplineRoad* RoadTerminal = TrafficTestHelpers::MakeTestRoad(TEXT("RoadTerminal"));
	TestNotNull(TEXT("Terminal road created"), RoadTerminal);

	TArray<ASplineRoad*> NoNextRoads;
	Net->RegisterLane(RoadTerminal, nullptr, nullptr, NoNextRoads);

	const FAdjacency* Adjacency = Net->GetAdjacency(RoadTerminal);
	TestNotNull(TEXT("Adjacency for terminal road should exist"), Adjacency);

	if (!Adjacency)
	{
		return false;
	}

	TestNull(TEXT("Terminal road should not have left adjacency"), Adjacency->Left.Get());
	TestNull(TEXT("Terminal road should not have right adjacency"), Adjacency->Right.Get());
	TestEqual(TEXT("Terminal road should have zero next roads"), Adjacency->Next.Num(), 0);

	return true;
}

#endif