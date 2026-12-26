// Copyright (c) 2026 Westward Studio. All Rights Reserved.
using AEBuildTool;

public class VirtualInputLibraryModule : ModuleRules
{
    public VirtualInputLibraryModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.Plugin;
        PublicIncludePaths.Add("../../../../../PluginSDK/Expose");
    }
}
