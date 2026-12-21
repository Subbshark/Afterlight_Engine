// Copyright (c) 2026 Westward Studio. All Rights Reserved.

using AEBuildTool;

// Developer-only evidence for a new windowing host. Not an export runtime.
public class AEWindowProbeTarget : TargetRules
{
    public AEWindowProbeTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Program;
        OutputName = "ae_window_probe";
        ExtraModuleNames.AddRange(new string[] {
            "WindowProbeApp"
        });
    }
}
