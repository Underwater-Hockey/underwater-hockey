using UnrealBuildTool;

public class PoolSnorkeler : ModuleRules
{
	public PoolSnorkeler(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"EnhancedInput",
			"AssetRegistry",
			// AAIController (Source/PoolSnorkeler/SnorkelerAIController.*). No behaviour trees, no
			// navmesh - just the controller base class and its path-following component.
			"AIModule",
			// FJsonSerializer / FJsonObject and FJsonObjectConverter for the headless simulation
			// harness (Source/PoolSnorkeler/SimHarness.*): run specs in, sample rows out.
			"Json",
			"JsonUtilities",
			// FSlateApplication::SetGameIsFakingTouchEvents, so `snorkeler.TouchControls 1` can drive
			// the touch overlay with the mouse in PIE without editing Project Settings
			// (Source/PoolSnorkeler/SnorkelerPlayerController.cpp). Both are already public
			// dependencies of Engine; they are named here so the include is honest.
			"Slate",
			"SlateCore",
			// FDisplayMetrics::RebuildDisplayMetrics for the notch / home-indicator safe area.
			"ApplicationCore",
			// UDeveloperSettings base of USnorkelerSettings (the persisted underwater-signal choice,
			// Source/PoolSnorkeler/SnorkelerSettings.*).
			"DeveloperSettings"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { });
	}
}
