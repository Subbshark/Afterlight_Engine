// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include "i_render_device.h"

namespace AE::Render {
struct VfxSpriteFrameContext;
inline constexpr std::size_t kVfxGpuRibbonMaxCapacity=4096U;
struct alignas(16) VfxGpuRibbonSegment final {
    std::array<float,4> startU{},endU{},sideWidth{},color0{},color1{},endWidthFrames{};
};
static_assert(sizeof(VfxGpuRibbonSegment)==96U);
struct alignas(16) VfxGpuRibbonParams final {
    std::array<float,4> camera{},forward{},dimensions{};
    std::array<std::uint32_t,4> controls{0U,2U,1U,0U};
};
static_assert(sizeof(VfxGpuRibbonParams)==64U);
[[nodiscard]] std::string BuildVfxGpuRibbonShader(std::string_view source,bool vertexFallback=false);
class VfxGpuRibbon final {
public:
    explicit VfxGpuRibbon(IRenderDevice& device) noexcept:m_device(device){}
    ~VfxGpuRibbon();
    VfxGpuRibbon(const VfxGpuRibbon&)=delete;
    VfxGpuRibbon& operator=(const VfxGpuRibbon&)=delete;
    [[nodiscard]] bool Initialize(std::size_t capacity,std::string* error=nullptr);
    [[nodiscard]] bool Prepare(BufferHandle particles,BufferHandle sourceDraw,const std::shared_ptr<void>& lease,
        const VfxSpriteFrameContext& view,float width,float tileLength,std::uint32_t trailLength);
    [[nodiscard]] BufferHandle GetSegments()const noexcept{return m_segments;}
    [[nodiscard]] BufferHandle GetDrawCommand()const noexcept{return m_draw;}
private:
    IRenderDevice& m_device;
    PipelineHandle m_pipeline=kInvalidPipelineHandle;
    BufferHandle m_segments=kInvalidBufferHandle,m_draw=kInvalidBufferHandle,m_params=kInvalidBufferHandle;
    std::shared_ptr<void> m_lease;
    std::size_t m_capacity=0;
};
}
