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
			// UProceduralMeshComponent: the swimmers' skinned skin-and-suit body and their heads
			// (Source/PoolSnorkeler/SnorkelerBodyMesh.*). A runtime engine plugin with no platform
			// deny list, so it builds for iOS; enabled explicitly in PoolSnorkeler.uproject.
			"ProceduralMeshComponent",
			// USynthComponent / ISoundGenerator: the procedural water sounds are synthesised on the
			// audio render thread (Source/PoolSnorkeler/SnorkelerWaterAudio.*, docs/audio.md). A core
			// runtime module with no platform restriction; iOS's AudioMixerAudioUnit backend is built on it.
			"AudioMixer",
			// FMeshDescription + FMeshDescriptionBuilder -> UStaticMesh::BuildFromMeshDescriptions: the
			// MK1-style pusher plate is generated at runtime and shared by every swimmer
			// (Source/PoolSnorkeler/SnorkelerStickMesh.*). All three are runtime engine modules.
			"MeshDescription",
			"StaticMeshDescription",
			"MeshConversion"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { });
	}
}
