using UnrealBuildTool;

public class CatSimulator : ModuleRules
{
	public CatSimulator(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
		bUseUnity = true;

		PublicIncludePaths.AddRange(new string[] {
			ModuleDirectory + "/Public",
			ModuleDirectory + "/Public/Core",
			ModuleDirectory + "/Public/Character",
			ModuleDirectory + "/Public/AI",
			ModuleDirectory + "/Public/World",
			ModuleDirectory + "/Public/Audio",
			ModuleDirectory + "/Public/UI",
		});

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "InputCore", "EnhancedInput",
			"AIModule", "NavigationSystem", "GameplayTasks",
			"UMG", "Slate", "SlateCore",
			"AudioMixer", "AudioExtensions", "SignalProcessing",
			"PhysicsCore", "Chaos", "AnimationCore", "Json", "JsonUtilities",
			"CinematicCamera", "RenderCore", "RHI", "Renderer", "Niagara", "AssetRegistry", "MoviePlayer",
			"HairStrandsCore"
		});

		PrivateDependencyModuleNames.AddRange(new string[] { "Projects", "ImageWrapper", "ImageCore", "ApplicationCore" });
	}
}
