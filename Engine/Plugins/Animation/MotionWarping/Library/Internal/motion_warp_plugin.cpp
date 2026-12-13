// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "ae_plugin.hpp"
#include "motion_warp_nodes.h"

#include <cstddef>

namespace {
int Initialize() {
    const auto* graph = ae::Plugin::Graph();
    if (!graph || graph->header.structSize < offsetof(AeGraphService, nodeTypeStructSize)+sizeof(graph->nodeTypeStructSize) ||
        graph->nodeTypeStructSize < offsetof(AeGraphNodeType, displayName)) return 1;
    const auto groundWarp = AE::MotionWarping::Nodes::MakeGroundWarpNode();
    if (graph->registerNodeType(ae::Plugin::Host(), &groundWarp) != AE_OK) return 1;
    const auto traversal = AE::MotionWarping::Nodes::MakeAdaptiveTraversalNode(groundWarp);
    return graph->registerNodeType(ae::Plugin::Host(), &traversal) == AE_OK ? 0 : 1;
}
void Shutdown() {}
const char* const capabilities[]{AE_CAPABILITY_RUNTIME_GRAPH};
} // namespace
AE_DEFINE_PLUGIN("ae.motionwarping", "Motion Warping", 0U, 1U, 0U, capabilities, Initialize, Shutdown)
