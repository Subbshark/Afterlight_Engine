// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include "ae_graph.h"

namespace AE::MotionWarping {
[[nodiscard]] bool FitRootRoute(const AeGraphRootRouteRequest& request,
                                float maxScale, AeGraphRootRouteKey* out) noexcept;
}
