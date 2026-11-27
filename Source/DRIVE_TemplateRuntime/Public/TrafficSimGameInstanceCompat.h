// Compatibilidad con el contenido copiado de DRIVE_TrafficSimBase (coches de trafico y su evacuacion de tunel).
// En ese proyecto, TunelGameInstance y varios widgets heredan de UDriveGameInstance del modulo DRIVE_TrafficSimBase, que
// aqui no existe. Esta clase tiene su misma interfaz (para que esos Blueprints carguen y compilen) pero NO hace nada:
// el Subfluvial sigue usando su propio UDriveGameInstance. Redirecciones en Config/DefaultEngine.ini [CoreRedirects].
#pragma once

#include "CoreMinimal.h"
#include "Engine/GameInstance.h"
#include "TrafficSimGameInstanceCompat.generated.h"

class UUserWidget;

UENUM(BlueprintType)
enum class ETrafficSimPlayMode : uint8
{
	Ninguno     UMETA(DisplayName = "Sin Seleccionar"),
	Instructor  UMETA(DisplayName = "Instructor"),
	Controlador UMETA(DisplayName = "Controlador"),
	Developer   UMETA(DisplayName = "Developer")
};

UCLASS()
class DRIVE_TEMPLATERUNTIME_API UTrafficSimGameInstanceCompat : public UGameInstance
{
	GENERATED_BODY()

public:
	UPROPERTY(EditDefaultsOnly, Category = "UI")
	TSubclassOf<UUserWidget> SecondaWindowWidgetClass;

	UPROPERTY(BlueprintReadOnly, Category = "UI")
	TObjectPtr<UUserWidget> Scada;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Multiplayer")
	ETrafficSimPlayMode playMode = ETrafficSimPlayMode::Ninguno;

	UFUNCTION(BlueprintCallable, Category = "Multiplayer")
	void CreateSecondWindow();

	UFUNCTION(BlueprintCallable, Category = "Multiplayer")
	void DestroySecondWindow();

	UFUNCTION(BlueprintCallable, Category = "Files")
	static bool SaveJsonToFile(FString WindowTitle, FString DefaultName, FString TextToSave);

	UFUNCTION(BlueprintCallable, Category = "Files")
	static bool LoadJsonFromFile(FString WindowTitle, FString& TextToLoad);
};
