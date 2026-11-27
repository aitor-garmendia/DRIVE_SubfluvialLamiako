#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TrafficCsvImportLibrary.generated.h"

USTRUCT(BlueprintType)
struct FTrafficCsvDirectionValues
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	FString DirectionName;

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	float Intensity = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	float Speed = 0.f;

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	float Heavy = 0.f;
};

USTRUCT(BlueprintType)
struct FTrafficCsvHourRow
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	FDateTime DateTime;

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	FString SlotLabel;

	UPROPERTY(BlueprintReadOnly, Category = "Traffic|CSV")
	TArray<FTrafficCsvDirectionValues> Directions;
};

UCLASS()
class DRIVE_TRAFFICRUNTIME_API UTrafficCsvImportLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:

	UFUNCTION(BlueprintCallable, Category = "Traffic|CSV")
	static bool OpenTrafficCsvDialog(FString& OutFilePath);

	UFUNCTION(BlueprintCallable, Category = "Traffic|CSV")
	static bool LoadTrafficCsvFile(
		const FString& FilePath,
		TArray<FTrafficCsvHourRow>& OutRows,
		FString& OutError
	);

	UFUNCTION(BlueprintCallable, Category = "Traffic|CSV")
	static void GetAvailableCsvDirections(
		const TArray<FTrafficCsvHourRow>& Rows,
		TArray<FString>& OutDirections
	);

	UFUNCTION(BlueprintCallable, Category = "Traffic|CSV")
	static bool GetValuesForDirectionName(
		const FTrafficCsvHourRow& Row,
		const FString& DirectionName,
		float& OutIntensity,
		float& OutHeavy,
		float& OutSpeed
	);
};