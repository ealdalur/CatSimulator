using UnrealBuildTool;

public class CatSimulatorEditor : ModuleRules
{
	public CatSimulatorEditor(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "CatSimulator", "HairStrandsCore"
		});
		PrivateDependencyModuleNames.AddRange(new string[] {
			"UnrealEd", "MaterialEditor", "AssetTools", "AssetRegistry", "PhysicsCore", "NavigationSystem",
			"Json", "JsonUtilities", "Projects", "LevelEditor", "EditorScriptingUtilities", "StaticMeshDescription",
			"MeshDescription", "AudioMixer", "StaticMeshEditor", "PhysicsUtilities", "EditorSubsystem", "Slate", "SlateCore",
			"HairStrandsEditor"
		});
	}
}
