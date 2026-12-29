// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class StorageTeleporter : ModuleRules
{
	public StorageTeleporter(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"FactoryGame",
				"SML",
			}
		);

		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"Slate",
				"SlateCore",
				"UMG",
			}
		);
	}
}
