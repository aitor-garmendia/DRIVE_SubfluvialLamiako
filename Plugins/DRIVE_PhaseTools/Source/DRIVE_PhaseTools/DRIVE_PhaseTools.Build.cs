using UnrealBuildTool;

public class DRIVE_PhaseTools : ModuleRules
{
	public DRIVE_PhaseTools(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore", "UnrealEd", "EditorFramework", "LevelEditor",
			"WorkspaceMenuStructure"
		});
	}
}
