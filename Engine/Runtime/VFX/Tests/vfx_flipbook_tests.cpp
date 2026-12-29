// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_flipbook.h"
#include <gtest/gtest.h>
#include <algorithm>
#include <limits>

namespace AE::VFX::Tests {
TEST(VfxFlipbookTest, GasBakeDeterministicDistinctFramesAndSafeBorders) {
    for (const auto kind : {BuiltinFlipbook::Fire,BuiltinFlipbook::Smoke}) {
        const auto atlas=BakeBuiltinFlipbook(kind);
        ASSERT_EQ(atlas.size(), std::size_t(kBuiltinFlipbookSize)*kBuiltinFlipbookSize*4U);
        EXPECT_EQ(atlas,BakeBuiltinFlipbook(kind));
        unsigned int different=0;
        for (int tileY=0;tileY<kBuiltinFlipbookGrid;++tileY) for (int tileX=0;tileX<kBuiltinFlipbookGrid;++tileX) {
            unsigned int visible=0, soft=0;
            for (int y=0;y<kBuiltinFlipbookCell;++y) for (int x=0;x<kBuiltinFlipbookCell;++x) {
                const auto offset=4U*(std::size_t(tileY*kBuiltinFlipbookCell+y)*kBuiltinFlipbookSize+tileX*kBuiltinFlipbookCell+x);
                const auto alpha=std::to_integer<unsigned int>(atlas[offset+3U]);
                if (x==0||y==0||x==kBuiltinFlipbookCell-1||y==kBuiltinFlipbookCell-1) EXPECT_EQ(alpha,0U);
                if (alpha>24U) ++visible;
                if (alpha>0U && alpha<200U) ++soft;
                if (tileX||tileY) {
                    const auto base=4U*(std::size_t(y)*kBuiltinFlipbookSize+x);
                    if (atlas[base+3U]!=atlas[offset+3U]) ++different;
                }
            }
            EXPECT_GT(visible,100U);
            EXPECT_GT(soft,100U);
        }
        EXPECT_GT(different,1000U);
    }
    EXPECT_TRUE(BakeBuiltinFlipbook(BuiltinFlipbook::None).empty());
    EXPECT_FLOAT_EQ(BuiltinFlipbookFrame(0.5F),7.5F);
    EXPECT_FLOAT_EQ(BuiltinFlipbookFrame(2.0F),15.0F);
    EXPECT_FLOAT_EQ(BuiltinFlipbookFrame(std::numeric_limits<float>::quiet_NaN()),0.0F);
}
} // namespace AE::VFX::Tests
