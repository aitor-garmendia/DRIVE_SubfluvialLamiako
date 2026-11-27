#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/AutomationTest.h"
#include "Objects/TrafficCar.h"
#include "Objects/TrafficDriverProfile.h"

namespace TrafficDriverProfileTestHelpers
{
	static ATrafficCar* MakeCar(const TCHAR* Name)
	{
		ATrafficCar* Car = NewObject<ATrafficCar>(GetTransientPackage(), FName(Name));
		Car->bAutoDeriveBrakingParams = false;
		Car->MaxSpeedKmh = 50.f;
		Car->IDM_MaxAccelCmps2 = 300.f;
		Car->IDM_ComfortableDecelCmps2 = 250.f;
		Car->Normal_T_Front = 1.0f;
		Car->LaneChangeDuration = 1.0f;
		Car->LaneChangeCooldownSec = 2.0f;
		return Car;
	}

	static UTrafficDriverProfile* MakeFixedProfile(const TCHAR* Name, float Speed, float Accel, float Gap)
	{
		UTrafficDriverProfile* P = NewObject<UTrafficDriverProfile>(GetTransientPackage(), FName(Name));
		P->DesiredSpeedFactor = FFloatInterval(Speed, Speed);
		P->MaxAccelFactor = FFloatInterval(Accel, Accel);
		P->HeadwayFactor = FFloatInterval(1.3f, 1.3f);
		P->ComfortDecelFactor = FFloatInterval(2.f, 2.f);
		P->LaneChangeGapFactor = FFloatInterval(Gap, Gap);
		P->LaneChangeDurationFactor = FFloatInterval(0.5f, 0.5f);
		P->LaneChangeCooldownFactor = FFloatInterval(0.5f, 0.5f);
		return P;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficDriverProfileNoProfileIsNoOpTest,
	"DRIVE.Traffic.DriverProfile.NoProfileKeepsBlueprintValues",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficDriverProfileNoProfileIsNoOpTest::RunTest(const FString& Parameters)
{
	ATrafficCar* Car = TrafficDriverProfileTestHelpers::MakeCar(TEXT("DriverProfile_NoOpCar"));

	Car->ApplyDriverProfile(nullptr);

	TestEqual(TEXT("MaxSpeed untouched"), Car->MaxSpeedKmh, 50.f);
	TestEqual(TEXT("IDM accel untouched"), Car->IDM_MaxAccelCmps2, 300.f);
	TestEqual(TEXT("IDM decel untouched"), Car->IDM_ComfortableDecelCmps2, 250.f);
	TestEqual(TEXT("Lane change duration untouched"), Car->LaneChangeDuration, 1.0f);
	TestEqual(TEXT("Headway factor = 1"), Car->DriverHeadwayFactor, 1.0f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficDriverProfileAppliesFactorsTest,
	"DRIVE.Traffic.DriverProfile.AppliesFactorsWithoutCompounding",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficDriverProfileAppliesFactorsTest::RunTest(const FString& Parameters)
{
	using namespace TrafficDriverProfileTestHelpers;

	ATrafficCar* Car = MakeCar(TEXT("DriverProfile_FactorsCar"));
	UTrafficDriverProfile* Aggressive = MakeFixedProfile(TEXT("DriverProfile_Aggressive"), 1.5f, 2.0f, 0.5f);

	// Aplicar dos veces: el resultado debe ser el mismo (los factores van sobre la base, no se acumulan).
	Car->ApplyDriverProfile(Aggressive);
	Car->ApplyDriverProfile(Aggressive);

	TestEqual(TEXT("ActiveDriverProfile set"), Car->ActiveDriverProfile.Get(), Aggressive);
	TestEqual(TEXT("MaxSpeed x1.5"), Car->MaxSpeedKmh, 75.f, 0.01f);
	TestEqual(TEXT("IDM accel x2"), Car->IDM_MaxAccelCmps2, 600.f, 0.01f);
	TestEqual(TEXT("IDM decel x2"), Car->IDM_ComfortableDecelCmps2, 500.f, 0.01f);
	TestEqual(TEXT("Headway factor"), Car->DriverHeadwayFactor, 1.3f, 0.001f);
	TestEqual(TEXT("Gap acceptance x0.5"), Car->Normal_T_Front, 0.5f, 0.001f);
	TestEqual(TEXT("Lane change duration x0.5"), Car->LaneChangeDuration, 0.5f, 0.001f);
	TestEqual(TEXT("Lane change cooldown x0.5"), Car->LaneChangeCooldownSec, 1.0f, 0.001f);

	// Cambiar de perfil y volver a ninguno: se recuperan los valores base.
	UTrafficDriverProfile* Calm = MakeFixedProfile(TEXT("DriverProfile_Calm"), 0.8f, 0.5f, 1.5f);
	Car->ApplyDriverProfile(Calm);
	TestEqual(TEXT("MaxSpeed x0.8 from base"), Car->MaxSpeedKmh, 40.f, 0.01f);
	TestEqual(TEXT("IDM accel x0.5 from base"), Car->IDM_MaxAccelCmps2, 150.f, 0.01f);

	Car->ApplyDriverProfile(nullptr);
	TestEqual(TEXT("MaxSpeed restored"), Car->MaxSpeedKmh, 50.f, 0.01f);
	TestEqual(TEXT("IDM accel restored"), Car->IDM_MaxAccelCmps2, 300.f, 0.01f);
	TestEqual(TEXT("IDM decel restored"), Car->IDM_ComfortableDecelCmps2, 250.f, 0.01f);
	TestEqual(TEXT("Gap restored"), Car->Normal_T_Front, 1.0f, 0.001f);
	TestEqual(TEXT("Headway factor restored"), Car->DriverHeadwayFactor, 1.0f, 0.001f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FTrafficDriverProfileSpeedProfileReapplyTest,
	"DRIVE.Traffic.DriverProfile.SurvivesRoadSpeedProfileChange",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FTrafficDriverProfileSpeedProfileReapplyTest::RunTest(const FString& Parameters)
{
	using namespace TrafficDriverProfileTestHelpers;

	ATrafficCar* Car = MakeCar(TEXT("DriverProfile_RoadProfileCar"));
	Car->HighwaySpeedProfile.MaxSpeedKmh = 100.f;

	Car->ApplyDriverProfile(MakeFixedProfile(TEXT("DriverProfile_Fast"), 1.2f, 1.f, 1.f));

	// El perfil de via reescribe MaxSpeedKmh; el factor del conductor debe seguir aplicado.
	Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Highway);
	TestEqual(TEXT("Highway 100 x1.2"), Car->MaxSpeedKmh, 120.f, 0.01f);

	Car->ApplyRoadSpeedProfile(ETrafficRoadSpeedProfile::Highway);
	TestEqual(TEXT("Still 120 after reapplying (no compounding)"), Car->MaxSpeedKmh, 120.f, 0.01f);
	return true;
}

#endif
