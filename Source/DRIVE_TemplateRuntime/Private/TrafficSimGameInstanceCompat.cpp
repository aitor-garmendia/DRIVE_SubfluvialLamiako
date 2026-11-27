#include "TrafficSimGameInstanceCompat.h"

DEFINE_LOG_CATEGORY_STATIC(LogTrafficSimCompat, Log, All);

void UTrafficSimGameInstanceCompat::CreateSecondWindow()
{
	UE_LOG(LogTrafficSimCompat, Warning, TEXT("CreateSecondWindow: la ventana SCADA de TrafficSimBase no existe en este proyecto"));
}

void UTrafficSimGameInstanceCompat::DestroySecondWindow()
{
}

bool UTrafficSimGameInstanceCompat::SaveJsonToFile(FString WindowTitle, FString DefaultName, FString TextToSave)
{
	UE_LOG(LogTrafficSimCompat, Warning, TEXT("SaveJsonToFile no disponible en este proyecto"));
	return false;
}

bool UTrafficSimGameInstanceCompat::LoadJsonFromFile(FString WindowTitle, FString& TextToLoad)
{
	UE_LOG(LogTrafficSimCompat, Warning, TEXT("LoadJsonFromFile no disponible en este proyecto"));
	return false;
}
