// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class DRIVE_TemplateRuntime : ModuleRules
{
	public DRIVE_TemplateRuntime(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
	
		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"Slate",
			"SlateCore",
			"AnimationCore",
			"AnimGraphRuntime",
			"EnhancedInput",
			"RHI",
			"RenderCore",
			"ChaosVehicles",
			"UMG",
			"DRIVE_Core",
			"DRIVE_UE"
		});

		PrivateDependencyModuleNames.AddRange(new string[] {  });

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });
		
		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
