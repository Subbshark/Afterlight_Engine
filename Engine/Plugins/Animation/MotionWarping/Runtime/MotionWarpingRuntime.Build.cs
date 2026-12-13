// Copyright (c) 2026 Westward Studio. All Rights Reserved.
using AEBuildTool;
public class MotionWarpingRuntimeModule : ModuleRules
{
    public MotionWarpingRuntimeModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.PluginCore;
        PublicIncludePaths.Add("../../../../PluginSDK/Expose");
    }
}
