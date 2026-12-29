// Copyright (c) 2026 Westward Studio. All Rights Reserved.

using AEBuildTool;

public class PackModule : ModuleRules
{
    public PackModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.StaticLibrary;
        PublicSystemLibraries.Add("z");

        PublicDependencyModuleNames.AddRange(new string[] {
            "Engine",
            "Platform",
            "Asset",
            "Scene",
            "VFX"
        });

        ExcludedFiles.AddRange(new string[] {
            "app/"
        });
    }
}
