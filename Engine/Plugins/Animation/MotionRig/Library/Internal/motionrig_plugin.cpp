// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "motionrig_nodes.h"

#include "ae_plugin.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace AE::MotionRig::Nodes {
uint32_t Copy(const char *text, char *out, uint32_t capacity) {
    const auto length = static_cast<uint32_t>(std::strlen(text));
    if (out && capacity) {
        const auto n = std::min(length, capacity - 1);
        std::memcpy(out, text, n);
        out[n] = 0;
    }
    return length + 1;
}
float Number(const AeGraphNodeView *node, const char *key, float fallback) {
    double value = fallback;
    if (ae::Plugin::Graph()->settingNumber(node, key, &value) != AE_OK)
        return fallback;
    return static_cast<float>(value);
}
std::string Text(const AeGraphNodeView *node, const char *key, const char *fallback) {
    char value[256]{};
    const uint32_t needed = ae::Plugin::Graph()->settingText(node, key, value, sizeof(value));
    return needed == 0 ? fallback : needed > sizeof(value) ? "" : value;
}

int32_t Step(void *, void *, const AeGraphStepContext *, const AeGraphStep *, AeGraphPlayback *) { return 0; }

void GuideKeys(AeGraphTargetGuide& out) {
    Copy("target_x",out.offsetKeys[0],sizeof(out.offsetKeys[0]));
    Copy("target_y",out.offsetKeys[1],sizeof(out.offsetKeys[1]));
    Copy("target_z",out.offsetKeys[2],sizeof(out.offsetKeys[2]));
}

} // namespace AE::MotionRig::Nodes

namespace {
int Initialize() {
    const auto *graph = ae::Plugin::Graph();
    if (!graph || graph->header.version < AE_GRAPH_POSE_MODIFIER_VERSION ||
        graph->header.structSize < offsetof(AeGraphService, nodeTypeStructSize) + sizeof(graph->nodeTypeStructSize) ||
        graph->nodeTypeStructSize < offsetof(AeGraphNodeType, rootWarpWindow))
        return 1;

    using namespace AE::MotionRig::Nodes;
    const AeGraphNodeType types[]{
        MakeArmNode(true),
        MakeArmNode(false),
        MakePlantedTurnNode(),
        MakeEyeFocusNode(),
        MakeGripNode(false),
        MakeGripNode(true),
    };
    for (const auto &type : types) {
        if (graph->registerNodeType(ae::Plugin::Host(), &type) != AE_OK)
            return 1;
    }
    return 0;
}
void Shutdown() {}
const char *const capabilities[]{AE_CAPABILITY_RUNTIME_GRAPH};
} // namespace
AE_DEFINE_PLUGIN("ae.motionrig", "MotionRig", 0U, 1U, 0U, capabilities, Initialize, Shutdown)
