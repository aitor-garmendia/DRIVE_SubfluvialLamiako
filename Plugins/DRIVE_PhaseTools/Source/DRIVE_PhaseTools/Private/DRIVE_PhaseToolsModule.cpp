#include "PhaseEdMode.h"
#include "PhaseModel.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "GameFramework/Actor.h"
#include "Containers/Ticker.h"
#include "HAL/IConsoleManager.h"
#include "EditorModeRegistry.h"
#include "Modules/ModuleManager.h"
#include "Styling/AppStyle.h"

#define LOCTEXT_NAMESPACE "DRIVE_PhaseTools"

static FAutoConsoleCommand CmdPhaseMode(TEXT("drive.Fases.Modo"), TEXT("Entra o sale del modo Fases de obra."),
	FConsoleCommandDelegate::CreateLambda([] { GLevelEditorModeTools().ActivateMode(FPhaseEdMode::Id, true); }));

static FAutoConsoleCommand CmdPhaseIssues(TEXT("drive.Fases.Conflictos"), TEXT("Cuenta los conflictos entre piezas. Con 'todo', tambien las que se pisan."),
	FConsoleCommandWithArgsDelegate::CreateLambda([](const TArray<FString>& A)
	{
		const double T0 = FPlatformTime::Seconds();
		int32 N[3] = { 0, 0, 0 };
		for (const FPhaseIssue& I : PhaseModel::FindIssues(GEditor->GetEditorWorldContext().World(), A.Num() > 0))
		{
			if (N[(int32)I.Type]++ < 4)
			{
				UE_LOG(LogTemp, Display, TEXT("CONFLICTO %d %s: %s"), (int32)I.Type, I.A.IsValid() ? *I.A->GetActorLabel() : TEXT("-"), *I.Text);
			}
		}
		UE_LOG(LogTemp, Display, TEXT("CONFLICTOS invisibles=%d varias_fases=%d se_pisan=%d (%.1f s)"), N[0], N[1], N[2], FPlatformTime::Seconds() - T0);
	}));

class FDRIVE_PhaseToolsModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		FEditorModeRegistry::Get().RegisterMode<FPhaseEdMode>(FPhaseEdMode::Id, LOCTEXT("Mode", "Fases de obra"),
			FSlateIcon(FAppStyle::GetAppStyleSetName(), "LevelEditor.Tabs.Layers"), true, 9001);
		// Al abrir un mapa se vuelven a ver las fases que se eligieron la ultima vez.
		// El aviso de "mapa abierto" llega antes de que el editor termine de preparar las piezas y la eleccion se perdia: se repite
		// durante el primer minuto, solo hasta que el usuario toque las fases.
		MapHandle = FEditorDelegates::OnMapOpened.AddLambda([](const FString&, bool)
		{
			PhaseModel::bTouchedByUser = false;
			for (const float Delay : { 0.5f, 3.f, 8.f, 20.f, 45.f })
			{
				FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
				{
					UWorld* World = GEditor && !GEditor->PlayWorld ? GEditor->GetEditorWorldContext().World() : nullptr;
					TSet<FName> Wanted;
					if (World && !PhaseModel::bTouchedByUser && PhaseModel::Recall(World, Wanted))
					{
						const int32 N = PhaseModel::Apply(World, Wanted, false);
						UE_LOG(LogTemp, Display, TEXT("FASES al abrir: %d piezas mostradas u ocultadas"), N);
					}
					return false;
				}), Delay);
			}
		});
	}

	virtual void ShutdownModule() override
	{
		FEditorDelegates::OnMapOpened.Remove(MapHandle);
		FEditorModeRegistry::Get().UnregisterMode(FPhaseEdMode::Id);
	}

private:
	FDelegateHandle MapHandle;
};

IMPLEMENT_MODULE(FDRIVE_PhaseToolsModule, DRIVE_PhaseTools)

#undef LOCTEXT_NAMESPACE
