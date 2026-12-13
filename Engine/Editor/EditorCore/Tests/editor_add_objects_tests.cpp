// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "../Internal/shell/editor_add_objects.h"

#include <gtest/gtest.h>

namespace AE::Editor::Tests {

TEST(EditorAddObjectsTest, LegacyFullBodyIKIsLoadableButCannotBeAdded) {
    using Kind = Scene::Objects::SceneObjectKind;
    EXPECT_FALSE(IsObjectOffered(Kind::FullBodyIK3D, AddObjectContext::Level));
    EXPECT_FALSE(IsObjectOffered(Kind::FullBodyIK3D, AddObjectContext::Entity));
    EXPECT_NE(Scene::Objects::FindSceneObjectDescriptor("full_body_ik_3d"), nullptr);
    EXPECT_TRUE(IsObjectOffered(Kind::TwoBoneIK3D, AddObjectContext::Entity));
    EXPECT_TRUE(IsObjectOfferedForRoot(Kind::TwoBoneIK3D, EntityRoot::Character));
    EXPECT_TRUE(IsObjectOffered(Kind::BoneAttachment3D, AddObjectContext::Entity));
}

} // namespace AE::Editor::Tests
