// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "Core/Logging/Expose/log_format.h"

static_assert(FMT_VERSION == 120100, "Use the pinned Apple fmt dependency");

int main() {
    const auto message = AE::Debug::FormatLogMessage("{}: {:04d} {:.2f}", "ready", 7, 1.25);
    return message == "ready: 0007 1.25" ? 0 : 1;
}
