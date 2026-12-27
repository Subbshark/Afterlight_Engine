// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "vfx_material_graph.h"
#include "built_in_shaders.h"
#include <algorithm>
#include <cmath>
#include <string_view>

namespace AE::Render {
namespace {
bool ReplaceUnique(std::string& s,std::string_view needle,std::string_view replacement) {
    const auto at=s.find(needle);
    if(at==std::string::npos || s.find(needle,at+needle.size())!=std::string::npos)return false;
    s.replace(at,needle.size(),replacement);return true;
}
}
VfxMaterialGraphData CompileVfxMaterialGraph(const Asset::MaterialGraphAsset& graph) {
    VfxMaterialGraphData data;
    using K=Asset::MaterialGraphNodeKind;
    if(graph.nodes.size()>128U){data.error="VFX fragment graph exceeds 128-node budget";return data;}
    for(const auto& n:graph.nodes) {
        if(n.kind==K::ObjectPosition || n.kind==K::EyeDistance || n.kind==K::TangentViewDirection ||
           n.kind==K::ObjectSpaceVertex) {
            data.error=std::string("VFX fragment graph does not provide ")+Asset::MaterialGraphNodeKindName(n.kind);
            return data;
        }
        if(n.kind==K::PbrOutput) {
            for(const auto& link:graph.links) {
                if(link.toNodeId==n.id && link.toInputIndex!=0 && link.toInputIndex!=3 && link.toInputIndex!=4) {
                    data.error="VFX fragment graph supports Base Color, Emissive and Opacity outputs only";
                    return data;
                }
            }
        }
    }
    const auto compiled=Asset::CompileMaterialGraphToGlsl(graph);
    if(!compiled.ok) {
        data.error=compiled.errors.empty()?"VFX graph compilation failed":compiled.errors.front();
        return data;
    }
    if(compiled.textureSlots.size()>kMaximumVfxGraphTextures) {
        data.error="VFX fragment graph supports at most four named texture slots";
        return data;
    }
    std::string snippet=compiled.snippet;
    // The ordinary graph compiler aliases samplers to the lit mesh's texture
    // units. VFX has separate sprite/depth textures; bind all graph samplers
    // independently to avoid aliasing those reserved units.
    for(const auto& slot:compiled.textureSlots) {
        const std::string prefix="#define "+slot.sampler+" ";
        const auto at=snippet.find(prefix);
        if(at==std::string::npos) {data.error="VFX graph texture declaration is missing";return data;}
        const auto end=snippet.find('\n',at);
        if(end==std::string::npos) {data.error="VFX graph texture declaration is incomplete";return data;}
        snippet.replace(at,end-at,"uniform sampler2D "+slot.sampler+";");
    }
    std::string source(Shader::BuiltIn::kVfxSpriteSource);
    const std::string declarations="out vec4 FragColor;\n"+snippet;
    if(!ReplaceUnique(source,"out vec4 FragColor;",declarations) ||
       !ReplaceUnique(source,"vec4 base = texSample * vColor * uMaterialTint;",R"GLSL(
    vec4 base = texSample * vColor * uMaterialTint;
    vec3 graphViewDelta = uCameraPosition - vWorldPosition;
    vec3 graphView = dot(graphViewDelta,graphViewDelta)>1e-10
        ? normalize(graphViewDelta) : vec3(0.0,0.0,1.0);
    vec3 graphCross = cross(dFdx(vWorldPosition),dFdy(vWorldPosition));
    vec3 graphNormal = dot(graphCross,graphCross)>1e-12 ? normalize(graphCross) : graphView;
    if (dot(graphNormal,graphView)<0.0) graphNormal = -graphNormal;
    aeCameraPosition = uCameraPosition;
    AeMaterialSurface graphSurface = EvaluateMaterialGraph(vCornerUv,graphNormal,graphView,vWorldPosition,uGraphTime);
    vec3 graphBase = any(isnan(graphSurface.baseColor)) || any(isinf(graphSurface.baseColor))
        ? vec3(1.0) : clamp(graphSurface.baseColor,vec3(0.0),vec3(16.0));
    float graphOpacity = isnan(graphSurface.opacity) || isinf(graphSurface.opacity) ? 1.0 : clamp(graphSurface.opacity,0.0,1.0);
    base.rgb *= graphBase;
    base.a *= graphOpacity;
#if AE_GRAPH_BLEND_MODE == 1
    if(graphOpacity<AE_GRAPH_ALPHA_CUTOFF) discard;
#endif
    vec3 graphGlow = (any(isnan(graphSurface.emissive)) || any(isinf(graphSurface.emissive))
        ? vec3(0.0) : clamp(graphSurface.emissive,vec3(0.0),vec3(16.0)))*vColor.rgb*uMaterialTint.rgb;
)GLSL") ||
       !ReplaceUnique(source,"vec3 rgbOut = base.rgb * max(uEmissive, 0.0) + uMaterialEmissive;",
                      "vec3 rgbOut = base.rgb * max(uEmissive, 0.0) + uMaterialEmissive + graphGlow;") ||
       !ReplaceUnique(source,"(base.rgb * max(uEmissive, 0.0) + uMaterialEmissive) * alpha",
                      "(base.rgb * max(uEmissive, 0.0) + uMaterialEmissive + graphGlow) * alpha")) {
        data.error="VFX material fragment integration hook missing or ambiguous";return data;
    }
    data.fragmentSource=std::move(source);
    data.parameters=compiled.parameters;
    data.textureSlots=compiled.textureSlots;
    return data;
}

std::vector<VfxGraphParameterValue> ResolveVfxGraphParameters(
    const VfxMaterialGraphData& graph,const std::map<std::string,std::array<float,4>>& overrides) {
    std::vector<VfxGraphParameterValue> out;
    out.reserve(graph.parameters.size());
    for(const auto& p:graph.parameters) {
        VfxGraphParameterValue v{p.uniform,p.type,p.defaultValue};
        if(const auto it=overrides.find(p.name);it!=overrides.end() &&
           std::ranges::all_of(it->second,[](float x){return std::isfinite(x);}))v.value=it->second;
        out.push_back(std::move(v));
    }
    return out;
}
} // namespace AE::Render
