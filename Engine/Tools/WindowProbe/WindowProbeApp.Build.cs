// Copyright (c) 2026 Westward Studio. All Rights Reserved.

using AEBuildTool;

public class WindowProbeAppModule : ModuleRules
{
    public WindowProbeAppModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.StaticLibrary;
        PublicDependencyModuleNames.AddRange(new string[] {
            "Window",
            "Logging",
            "RHIShaderDialect"
        });
        // Reuse the engine's vendored Khronos declarations; no PRISM library or editor links.
        PrivateIncludePaths.AddRange(new string[] {
            "../../Runtime/Prism/Internal/gl"
        });
    }
}
