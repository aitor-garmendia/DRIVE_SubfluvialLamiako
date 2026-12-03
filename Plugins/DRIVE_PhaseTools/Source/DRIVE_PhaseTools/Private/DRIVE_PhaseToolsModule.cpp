#include "PhaseEdMode.h"
#include "PhaseModel.h"
#include "Editor.h"
#include "EditorModeManager.h"
#include "GameFramework/Actor.h"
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
		MapHandle = FEditorDelegates::OnMapOpened.AddLambda([](const FString&, bool)
		{
			UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
			TSet<FName> Wanted;
			if (PhaseModel::Recall(World, Wanted))
			{
				PhaseModel::Apply(World, Wanted, false);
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
