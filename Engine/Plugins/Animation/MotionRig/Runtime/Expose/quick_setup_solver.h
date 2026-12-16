// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"

namespace AE::MotionRig {
enum class QuickSetupKind { Stance, HandAnchor, Arm };
void QuickSetup(const AeGraphSetupRig&, QuickSetupKind, uint32_t action, AeGraphSetupOutput&) noexcept;
}
