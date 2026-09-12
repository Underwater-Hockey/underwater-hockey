using UnrealBuildTool;
using System.Collections.Generic;

public class PoolSnorkelerTarget : TargetRules
{
	public PoolSnorkelerTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		ExtraModuleNames.Add("PoolSnorkeler");
	}
}
