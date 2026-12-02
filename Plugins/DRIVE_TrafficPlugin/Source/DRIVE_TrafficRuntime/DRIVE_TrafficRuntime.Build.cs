using UnrealBuildTool;

public class DRIVE_TrafficRuntime : ModuleRules
{
    public DRIVE_TrafficRuntime(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

        PublicDependencyModuleNames.AddRange(new string[]
        {
            "Core",
            "CoreUObject",
            "Engine",
            "InputCore",
            "ChaosVehicles",
            "PhysicsCore",
            "MassSpawner",
            "MassNavigation",
            "MassZoneGraphNavigation",
            "MassEntity",
            "ZoneGraph",
            "NavigationSystem",
            "StateTreeModule",
            "MassAIBehavior",
            "MassCommon",
            "MassMovement",
            "DRIVE_Core",
            "DRIVE_UE",
            "ProceduralMeshComponent"
        });

        PrivateDependencyModuleNames.AddRange(new string[]
        {
            "Slate",
            "SlateCore",
            "UMG",
            "ApplicationCore",
            "DeveloperSettings",
            "ImageWrapper",
            "Json",
            "AssetRegistry",
            "AudioMixer",
            "RenderCore",
            "RHI"
        });
    }
}