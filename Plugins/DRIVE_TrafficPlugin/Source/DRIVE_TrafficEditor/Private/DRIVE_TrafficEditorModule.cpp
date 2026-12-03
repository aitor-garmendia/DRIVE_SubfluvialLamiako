#include "TrafficNetworkEdMode.h"
#include "TrafficEditorSettings.h"
#include "Objects/SplineRoad.h"
#include "Subsystems/TrafficLevelStreamerSubsystem.h"
#include "STrafficNetworkPanel.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "HAL/IConsoleManager.h"
#include "EngineUtils.h"
#include "EditorModeRegistry.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"

#define LOCTEXT_NAMESPACE "DRIVE_TrafficEditor"

static FAutoConsoleCommand CmdTrafficMode(TEXT("drive.Trafico.Modo"), TEXT("Entra o sale del modo Trafico del editor."),
	FConsoleCommandDelegate::CreateLambda([] { GLevelEditorModeTools().ActivateMode(FTrafficNetworkEdMode::Id, true); }));

static FAutoConsoleCommand CmdTrafficTest(TEXT("drive.Trafico.Probar"), TEXT("Pruebas del editor de carriles sin raton: mover, conectar, quitar, dibujar, borrar, deshacer, guardar, leer, ver."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
	{
		FTrafficNetworkEdMode* Mode = (FTrafficNetworkEdMode*)GLevelEditorModeTools().GetActiveMode(FTrafficNetworkEdMode::Id);
		TSharedPtr<STrafficNetworkPanel> P = Mode ? Mode->Panel() : nullptr;
		UE_LOG(LogTemp, Display, TEXT("PRUEBA_CARRIL %s: %s"), *FString::Join(A, TEXT(" ")), P ? *P->TestCommand(A) : TEXT("el modo no esta abierto"));
	}));

class FDRIVE_TrafficEditorModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		FEditorModeRegistry::Get().RegisterMode<FTrafficNetworkEdMode>(FTrafficNetworkEdMode::Id, LOCTEXT("Mode", "Tráfico"),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), "ClassIcon.SplineComponent"), true, 9000);

		PieHandle = FEditorDelegates::PostPIEStarted.AddRaw(this, &FDRIVE_TrafficEditorModule::OnPie);
	}

	virtual void ShutdownModule() override
	{
		FEditorDelegates::PostPIEStarted.Remove(PieHandle);
		FEditorModeRegistry::Get().UnregisterMode(FTrafficNetworkEdMode::Id);
	}

private:
	void OnPie(bool bSimulating)
	{
		UWorld* World = GEditor ? GEditor->PlayWorld.Get() : nullptr;
		const UTrafficEditorSettings* Set = GetDefault<UTrafficEditorSettings>();
		if (!World || !Set->bTrafficOnPlay || TActorIterator<ASplineRoad>(World))
		{
			return;
		}
		if (UTrafficLevelStreamerSubsystem* Streamer = World->GetSubsystem<UTrafficLevelStreamerSubsystem>())
		{
			Streamer->LoadTrafficLevel(Set->TrafficMap);
		}
	}

	FDelegateHandle PieHandle;
};

IMPLEMENT_MODULE(FDRIVE_TrafficEditorModule, DRIVE_TrafficEditor)

#undef LOCTEXT_NAMESPACE
