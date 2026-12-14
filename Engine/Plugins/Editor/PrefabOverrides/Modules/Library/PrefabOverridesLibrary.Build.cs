// Copyright (c) 2026 Westward Studio. All Rights Reserved.

using AEBuildTool;

public class PrefabOverridesLibraryModule : ModuleRules
{
    public PrefabOverridesLibraryModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.Plugin;
        PublicIncludePaths.Add("../../../../../PluginSDK/Expose");
    }
}
