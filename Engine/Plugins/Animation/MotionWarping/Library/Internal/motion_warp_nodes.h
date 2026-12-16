// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

namespace AE::MotionWarping::Nodes {
AeGraphNodeType MakeGroundWarpNode() noexcept;
AeGraphNodeType MakeAdaptiveTraversalNode(const AeGraphNodeType& groundWarp) noexcept;
} // namespace AE::MotionWarping::Nodes
