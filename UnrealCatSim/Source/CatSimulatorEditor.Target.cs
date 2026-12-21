using UnrealBuildTool;

public class CatSimulatorEditorTarget : TargetRules
{
	public CatSimulatorEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		CppStandard = CppStandardVersion.Cpp20;
		ExtraModuleNames.AddRange(new string[] { "CatSimulator", "CatSimulatorEditor" });
	}
}
