// Copyright (c) 2026 Westward Studio. All Rights Reserved.
using AEBuildTool;
public class PoseWarpingLibraryModule : ModuleRules
{
    public PoseWarpingLibraryModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.Plugin;
        PublicIncludePaths.Add("../../../../PluginSDK/Expose");
        PrivateDependencyModuleNames.Add("PoseWarpingRuntime");
    }
}
