// Copyright (c) 2026 Westward Studio. All Rights Reserved.
using AEBuildTool;

public class InputLabLibraryModule : ModuleRules
{
    public InputLabLibraryModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.Plugin;
        PublicIncludePaths.Add("../../../../../PluginSDK/Expose");
    }
}
