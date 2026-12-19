// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"

namespace AE::MotionWarping {
struct CharacterRouteSettings {
    float reach = .8F, minHeight = .30F, maxHeight = .85F, maxDepth = 1.10F, landingGap = .14F, overhead = .10F;
    float duration = .9F, mantleHeight = 1.65F, mantleDuration = 1.3F;
    float vaultTakeoffGap = .10F; // Capsule travel to the obstacle; separate from probe reach.
};
[[nodiscard]] AeGraphCharacterRoute PlanCharacterRoute(const AeGraphCharacterRouteRequest&,
                                                       const CharacterRouteSettings&) noexcept;
}
