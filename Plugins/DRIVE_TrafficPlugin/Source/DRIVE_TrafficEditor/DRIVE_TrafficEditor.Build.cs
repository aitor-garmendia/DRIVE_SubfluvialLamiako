using UnrealBuildTool;

public class DRIVE_TrafficEditor : ModuleRules
{
	public DRIVE_TrafficEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore", "UnrealEd", "EditorFramework", "LevelEditor",
			"Json", "DRIVE_TrafficRuntime", "BlueprintGraph", "AssetRegistry"
		});
	}
}
