using UnrealBuildTool;

// Editor-only: the ArkPlaceholders commandlet (tools/ue/make_placeholders.py).
public class ArkPlaceholders : ModuleRules
{
	public ArkPlaceholders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		bEnforceIWYU = false;
		PrivateDependencyModuleNames.AddRange(new string[] {
			"Core", "CoreUObject", "Engine", "UnrealEd", "Json", "AssetRegistry",
		});
	}
}
