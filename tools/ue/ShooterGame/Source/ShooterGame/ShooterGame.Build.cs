// Stub module: ARK Mobile's /Script/ShooterGame classes, made from the SDK dump by tools/ue/gen_stubs.py
// so that blueprints in the editor can use them. Never cooked into a mod pak: the game has the real ones.
using UnrealBuildTool;

public class ShooterGame : ModuleRules
{
	public ShooterGame(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bEnforceIWYU = false;
		PublicDependencyModuleNames.AddRange(new string[] { "AIModule", "Core", "CoreUObject", "Engine", "GameplayTasks", "InputCore", "Slate", "SlateCore", "UMG" });
	}
}
