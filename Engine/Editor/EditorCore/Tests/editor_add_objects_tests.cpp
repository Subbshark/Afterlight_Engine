// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "../Internal/shell/editor_add_objects.h"

#include <gtest/gtest.h>

namespace AE::Editor::Tests {

TEST(EditorAddObjectsTest, RetiredObjectKindIsNotOffered) {
    using Kind = Scene::Objects::SceneObjectKind;
    const Kind retiredKind = static_cast<Kind>(static_cast<unsigned>(Kind::Player3D) + 1U);
    EXPECT_FALSE(IsObjectOffered(retiredKind, AddObjectContext::Level));
    EXPECT_FALSE(IsObjectOffered(retiredKind, AddObjectContext::Entity));
    EXPECT_EQ(Scene::Objects::FindSceneObjectDescriptor("full_body_ik_3d"), nullptr);
    EXPECT_TRUE(IsObjectOffered(Kind::TwoBoneIK3D, AddObjectContext::Entity));
    EXPECT_TRUE(IsObjectOfferedForRoot(Kind::TwoBoneIK3D, EntityRoot::Character));
    EXPECT_TRUE(IsObjectOffered(Kind::BoneAttachment3D, AddObjectContext::Entity));
    EXPECT_TRUE(IsObjectOffered(Kind::LocalSocketBinding3D, AddObjectContext::Entity));
    EXPECT_FALSE(IsObjectOffered(Kind::LocalSocketBinding3D, AddObjectContext::Level));
    EXPECT_TRUE(IsObjectOfferedForRoot(Kind::LocalSocketBinding3D, EntityRoot::Character));
}

} // namespace AE::Editor::Tests
