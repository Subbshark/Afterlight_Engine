// Copyright (c) 2026 Westward Studio. All Rights Reserved.

using AEBuildTool;

// Pure GLSL translation shared by the ShaderManager and the native window probe.
public class RHIShaderDialectModule : ModuleRules
{
    public RHIShaderDialectModule(ReadOnlyTargetRules Target) : base(Target)
    {
        Type = ModuleType.StaticLibrary;
        PublicDependencyModuleNames.AddRange(new string[] {
            "RHI"
        });
    }
}
