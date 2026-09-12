using UnrealBuildTool;
using System.Collections.Generic;

public class PoolSnorkelerEditorTarget : TargetRules
{
	public PoolSnorkelerEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("PoolSnorkeler");
	}
}
