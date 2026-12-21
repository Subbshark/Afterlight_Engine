// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

namespace AE::Editor {

// Accessed on the editor UI thread only. The owner is an identity token, never dereferenced.
inline const void*& CollisionInspectorOwner() noexcept {
    static const void* owner = nullptr;
    return owner;
}

} // namespace AE::Editor
