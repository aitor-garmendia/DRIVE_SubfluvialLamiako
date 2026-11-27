#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "TrafficBenchmarkMapCommandlet.generated.h"

/**
 * Genera el nivel /Game/TrafficSystem/Benchmark/TrafficBenchmarkMap.
 *   UnrealEditor-Cmd.exe <proyecto>.uproject -run=TrafficBenchmarkMap
 */
UCLASS()
class UTrafficBenchmarkMapCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UTrafficBenchmarkMapCommandlet();
	virtual int32 Main(const FString& Params) override;
};
