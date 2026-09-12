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
			"JsonUtilities"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { });
	}
}
