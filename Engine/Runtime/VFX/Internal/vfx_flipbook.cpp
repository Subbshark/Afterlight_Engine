// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_flipbook.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace AE::VFX {
namespace {
constexpr int kN = kBuiltinFlipbookCell;
constexpr int kCount = kN * kN;
using Field = std::array<float, kCount>;
constexpr int Id(int x, int y) noexcept { return y * kN + x; }
float Smooth(float a, float b, float x) noexcept {
    const float t = std::clamp((x-a)/(b-a),0.0F,1.0F);
    return t*t*(3.0F-2.0F*t);
}
float Sample(const Field& field, float x, float y) noexcept {
    x = std::clamp(x,0.0F,float(kN-1)); y = std::clamp(y,0.0F,float(kN-1));
    const int ix = int(x), iy = int(y);
    const int nx = std::min(ix+1,kN-1), ny = std::min(iy+1,kN-1);
    const float fx=x-float(ix), fy=y-float(iy);
    return std::lerp(std::lerp(field[Id(ix,iy)],field[Id(nx,iy)],fx),
                     std::lerp(field[Id(ix,ny)],field[Id(nx,ny)],fx),fy);
}
float Hash(int x,int y) noexcept {
    std::uint32_t n=std::uint32_t(x)*0x9e3779b9U ^ std::uint32_t(y)*0x85ebca6bU;
    n^=n>>16U; n*=0x7feb352dU; n^=n>>15U; n*=0x846ca68bU; n^=n>>16U;
    return float(n & 0x00ffffffU)/16777215.0F;
}
float Noise(float x,float y) noexcept {
    const int ix=int(std::floor(x)), iy=int(std::floor(y));
    const float fx=Smooth(0.0F,1.0F,x-float(ix)), fy=Smooth(0.0F,1.0F,y-float(iy));
    return std::lerp(std::lerp(Hash(ix,iy),Hash(ix+1,iy),fx),std::lerp(Hash(ix,iy+1),Hash(ix+1,iy+1),fx),fy);
}
float Detail(float x,float y) noexcept {
    return 0.56F*Noise(x,y)+0.29F*Noise(x*2.09F+13.0F,y*2.09F)+0.15F*Noise(x*4.21F,y*4.21F+17.0F);
}
void Advect(const Field& source, Field& output, const Field& u, const Field& v, float decay) {
    output.fill(0.0F);
    for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
        const int i=Id(x,y);
        output[i] = Sample(source,float(x)-u[i],float(y)-v[i])*decay;
    }
}
struct GasBake {
    Field u{}, v{}, nextU{}, nextV{}, density{}, heat{}, nextDensity{}, nextHeat{}, divergence{}, pressure{}, nextPressure{};
    void Step(float time, bool fire) {
        Advect(u,nextU,u,v,0.985F); Advect(v,nextV,u,v,0.985F);
        for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
            const int i=Id(x,y); const float a=float(x)*0.15F, b=float(y)*0.13F;
            // Analytic solenoidal perturbation drives the changing roll-up; buoyancy follows heat.
            const float t=time*0.13F;
            nextU[i] += 0.13F*std::sin(b+t)*std::cos(a-t*0.8F) + 0.055F*std::sin(2.1F*b-t);
            nextV[i] += -0.15F*std::sin(a-t*0.8F)*std::cos(b+t) + 0.18F*heat[i];
            nextU[i]=std::clamp(nextU[i],-2.8F,2.8F);
            nextV[i]=std::clamp(nextV[i],-1.6F,3.1F);
        }
        u=nextU; v=nextV;
        pressure.fill(0.0F); divergence.fill(0.0F);
        for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
            divergence[Id(x,y)]=0.5F*(u[Id(x+1,y)]-u[Id(x-1,y)]+v[Id(x,y+1)]-v[Id(x,y-1)]);
        }
        // The bounded projection makes the offline field less compressive without runtime work.
        for (int k=0;k<8;++k) {
            nextPressure.fill(0.0F);
            for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
                const int i=Id(x,y);
                nextPressure[i]=0.25F*(pressure[Id(x-1,y)]+pressure[Id(x+1,y)]+pressure[Id(x,y-1)]+pressure[Id(x,y+1)]-divergence[i]);
            }
            pressure.swap(nextPressure);
        }
        for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
            const int i=Id(x,y);
            u[i]-=0.5F*(pressure[Id(x+1,y)]-pressure[Id(x-1,y)]);
            v[i]-=0.5F*(pressure[Id(x,y+1)]-pressure[Id(x,y-1)]);
        }
        Advect(density,nextDensity,u,v,fire ? 0.976F : 0.986F);
        Advect(heat,nextHeat,u,v,fire ? 0.955F : 0.977F);
        density.swap(nextDensity); heat.swap(nextHeat);
        const float cx=float(kN)*0.50F + 3.6F*std::sin(time*0.19F)+1.3F*std::sin(time*0.37F);
        const float cy=fire ? 11.0F : 23.0F;
        const float radius=fire ? 8.5F : 12.5F;
        const float vertical=fire ? 5.0F : 8.0F;
        for (int y=1;y<kN-1;++y) for (int x=1;x<kN-1;++x) {
            const float dx=(float(x)-cx)/radius, dy=(float(y)-cy)/vertical;
            const float inject=std::max(0.0F,1.0F-dx*dx-dy*dy);
            if (inject<=0.0F) continue;
            const int i=Id(x,y);
            const float noise=0.8F+0.2F*std::sin(float(x)*0.5F+time*0.51F);
            density[i]=std::min(1.0F,density[i]+inject*noise*0.55F);
            heat[i]=std::min(1.0F,heat[i]+inject*(fire?0.93F:0.37F));
            v[i]=std::min(3.1F,v[i]+inject*(fire?0.47F:0.23F));
        }
    }
};
std::byte Byte(float x) noexcept { return static_cast<std::byte>(static_cast<unsigned int>(std::lround(std::clamp(x,0.0F,1.0F)*255.0F))); }
}

float BuiltinFlipbookFrame(float age) noexcept {
    return std::isfinite(age) ? std::clamp(age,0.0F,1.0F)*float(kBuiltinFlipbookGrid*kBuiltinFlipbookGrid-1) : 0.0F;
}
std::vector<std::byte> BakeBuiltinFlipbook(BuiltinFlipbook kind) {
    if (kind==BuiltinFlipbook::None) return {};
    const bool fire=kind==BuiltinFlipbook::Fire;
    auto gas=std::make_unique<GasBake>();
    std::vector<std::byte> atlas(std::size_t(kBuiltinFlipbookSize)*kBuiltinFlipbookSize*4U);
    // Warm up the finite field; every atlas cell samples a distinct sequential state.
    for (int step=0;step<54;++step) gas->Step(float(step),fire);
    for (int frame=0;frame<kBuiltinFlipbookGrid*kBuiltinFlipbookGrid;++frame) {
        for (int j=0;j<4;++j) gas->Step(float(54+frame*4+j),fire);
        const int tileX=frame%kBuiltinFlipbookGrid*kN, tileY=frame/kBuiltinFlipbookGrid*kN;
        for (int y=0;y<kN;++y) for (int x=0;x<kN;++x) {
            const float edge=Smooth(1.0F,8.0F,float(std::min({x,y,kN-1-x,kN-1-y})));
            const float time=float(frame)*0.11F;
            const float px=float(x)*0.14F,py=float(y)*0.14F-time;
            const float detail=Detail(px,py);
            const float warpX=float(x)+(Detail(px+9.0F,py)-0.5F)*(fire?2.0F:8.0F);
            const float warpY=float(y)+(Detail(px,py+12.0F)-0.5F)*(fire?2.0F:8.0F);
            const float d=std::clamp(Sample(gas->density,warpX,warpY)*(0.66F+detail*0.66F),0.0F,1.0F);
            const float h=std::clamp(Sample(gas->heat,warpX,warpY),0.0F,1.0F);
            float r,g,b,alpha;
            if (fire) {
                // Heat ramp, warm shell dark orange, incandescent inner core. Alpha remains density-driven.
                r=0.45F+0.55F*Smooth(0.03F,0.55F,h);
                g=0.04F+0.83F*Smooth(0.15F,0.97F,h);
                b=0.008F+0.46F*Smooth(0.59F,1.0F,h);
                alpha=edge*Smooth(0.025F,0.52F,d)*Smooth(0.01F,0.38F,h);
            } else {
                // Approximate baked surface scattering from density gradients and thickness.
                const float light=std::clamp(0.68F+(d-Sample(gas->density,warpX-3.0F,warpY+3.0F))*0.32F-d*0.16F+(detail-0.5F)*0.16F,0.18F,0.98F);
                r=light; g=light*0.98F; b=light*0.96F;
                alpha=edge*(1.0F-std::exp(-1.65F*d))*Smooth(0.015F,0.14F,d)*(0.68F+0.32F*detail);
            }
            const std::size_t out=(std::size_t(tileY+kN-1-y)*kBuiltinFlipbookSize+std::size_t(tileX+x))*4U;
            atlas[out]=Byte(r); atlas[out+1]=Byte(g); atlas[out+2]=Byte(b); atlas[out+3]=Byte(alpha);
        }
    }
    return atlas;
}
} // namespace AE::VFX
