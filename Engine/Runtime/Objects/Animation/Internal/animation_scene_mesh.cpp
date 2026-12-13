// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "animation_graph.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "asset_handle.h"
#include "entity_manager.h"
#include "mesh_asset.h"
#include "mesh_component.h"
#include "world_transform_component.h"

namespace AE {
namespace {
using V = Math::Vector3;
constexpr float infinity = std::numeric_limits<float>::infinity();
constexpr std::size_t maxTriangles = 65'536;
constexpr std::size_t maxCachedMeshes = 8;

V Min(V a, V b) { return {std::min(a.x,b.x), std::min(a.y,b.y), std::min(a.z,b.z)}; }
V Max(V a, V b) { return {std::max(a.x,b.x), std::max(a.y,b.y), std::max(a.z,b.z)}; }
float Axis(V a, unsigned axis) { return axis == 0 ? a.x : axis == 1 ? a.y : a.z; }
struct Bounds {
    V low{infinity,infinity,infinity}, high{-infinity,-infinity,-infinity};
    void Add(V p) { low = Min(low,p); high = Max(high,p); }
};
struct Triangle { V a, b, c, center; };
struct Node {
    Bounds box;
    std::uint32_t begin{}, end{}, left{}, right{};
};
struct Hit {
    float distance2 = infinity;
    V closest{};
    void Consider(V from, V to) {
        const float candidate = Math::LengthSquared(from - to);
        if (candidate < distance2) {
            distance2 = candidate;
            closest = to;
        }
    }
};
V OnSegment(V p, V a, V b) {
    const V d = b - a;
    const float length2 = Math::LengthSquared(d);
    return length2 > 0 ? a + d * std::clamp(Math::Dot(p - a, d) / length2, 0.0F, 1.0F) : a;
}
void PointTriangle(V p, const Triangle& t, Hit& hit) {
    const V n = Math::Cross(t.b - t.a, t.c - t.a);
    const float n2 = Math::LengthSquared(n);
    if (n2 > 0) {
        const V q = p - n * (Math::Dot(p - t.a,n)/n2);
        if (Math::Dot(Math::Cross(t.b - t.a, q - t.a), n) >= 0 &&
            Math::Dot(Math::Cross(t.c - t.b, q - t.b), n) >= 0 &&
            Math::Dot(Math::Cross(t.a - t.c, q - t.c), n) >= 0) {
            hit.Consider(p, q);
            return;
        }
    }
    hit.Consider(p, OnSegment(p,t.a,t.b));
    hit.Consider(p, OnSegment(p,t.b,t.c));
    hit.Consider(p, OnSegment(p,t.c,t.a));
}
void SegmentEdge(V a, V b, V c, V d, Hit& hit) {
    hit.Consider(a, OnSegment(a,c,d));
    hit.Consider(b, OnSegment(b,c,d));
    hit.Consider(OnSegment(c,a,b), c);
    hit.Consider(OnSegment(d,a,b), d);
    const V u = b - a, v = d - c, w = a - c;
    const float uu = Math::Dot(u,u), uv = Math::Dot(u,v), vv = Math::Dot(v,v);
    const float uw = Math::Dot(u,w), vw = Math::Dot(v,w);
    const float det = uu*vv - uv*uv;
    if (det > uu*vv*1.0e-7F) {
        const float alongU = (uv*vw - vv*uw)/det;
        const float alongV = (uu*vw - uv*uw)/det;
        if (alongU >= 0 && alongU <= 1 && alongV >= 0 && alongV <= 1)
            hit.Consider(a + u*alongU, c + v*alongV);
    }
}
bool RayHit(V o, V d, const Triangle& t, float& travel, bool& edge) {
    const V u = t.b - t.a, v = t.c - t.a;
    const V h = Math::Cross(d,v), q = o - t.a;
    const float det = Math::Dot(u,h);
    if (std::abs(det) <= 1.0e-7F * Math::Length(u) * Math::Length(h))
        return false;
    const float inv = 1 / det;
    const float s = inv * Math::Dot(q,h);
    const V w = Math::Cross(q,u);
    const float r = inv * Math::Dot(d,w);
    if (s < 0 || r < 0 || s + r > 1)
        return false;
    travel = inv * Math::Dot(v,w);
    edge = std::min({s,r,1-s-r}) < 1.0e-5F;
    return travel >= 0;
}
void SegmentTriangle(V a,V b,const Triangle& t,Hit& hit) {
    float travel;
    bool edge;
    if (RayHit(a,b-a,t,travel,edge) && travel <= 1) {
        hit.distance2 = 0;
        hit.closest = a + (b - a) * travel;
        return;
    }
    PointTriangle(a,t,hit);
    if (a == b)
        return;
    PointTriangle(b,t,hit);
    SegmentEdge(a,b,t.a,t.b,hit);
    SegmentEdge(a,b,t.b,t.c,hit);
    SegmentEdge(a,b,t.c,t.a,hit);
}
float LowerBound2(const Bounds& lhs,const Bounds& rhs,V scale) {
    const V low = rhs.low*scale, high = rhs.high*scale;
    const V gap = Max({0,0,0}, Max(lhs.low-high, low-lhs.high));
    return Math::LengthSquared(gap);
}
bool RayBox(V o,V d,const Bounds& box) {
    float near = 0, far = infinity;
    for (unsigned i=0;i<3;++i) {
        const float inv = 1 / Axis(d,i);
        const float t0 = (Axis(box.low,i)-Axis(o,i))*inv, t1 = (Axis(box.high,i)-Axis(o,i))*inv;
        near = std::max(near,std::min(t0,t1));
        far = std::min(far,std::max(t0,t1));
        if (near > far)
            return false;
    }
    return true;
}
} // namespace

namespace Asset {
struct MeshContactGeometry {
    const MeshAsset* source = nullptr; // Cache identity only; never dereferenced after construction.
    std::vector<Triangle> triangles;
    std::vector<Node> nodes;
    bool closed = false;

    const std::uint64_t revision;
    static std::uint64_t NextRevision() {
        static std::atomic<std::uint64_t> revision{0};
        return revision.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    explicit MeshContactGeometry(const MeshAsset& mesh) : source(&mesh), revision(NextRevision()) {
        using Key = std::array<float,3>;
        std::map<Key,std::uint32_t> positions;
        std::map<std::pair<std::uint32_t,std::uint32_t>,unsigned> uses;
        const auto weld = [&](V p) {
            return positions.try_emplace({p.x,p.y,p.z},static_cast<std::uint32_t>(positions.size())).first->second;
        };
        triangles.reserve(mesh.indices.size()/3);
        for (std::size_t i=0; i+2<mesh.indices.size(); i+=3) {
            const auto a = mesh.indices[i], b = mesh.indices[i+1], c = mesh.indices[i+2];
            if (std::max({a,b,c}) >= mesh.vertices.size())
                continue;
            const V x = mesh.vertices[a].position, y = mesh.vertices[b].position, z = mesh.vertices[c].position;
            if (!Math::IsFinite(x) || !Math::IsFinite(y) || !Math::IsFinite(z) ||
                Math::LengthSquared(Math::Cross(y-x,z-x)) <= 1.0e-24F)
                continue;
            triangles.push_back({x,y,z,(x+y+z)*(1.0F/3.0F)});
            const auto wa = weld(x), wb = weld(y), wc = weld(z);
            for (const auto& [aId,bId] : {std::pair{wa,wb},std::pair{wb,wc},std::pair{wc,wa}}) {
                ++uses[{std::min(aId,bId),std::max(aId,bId)}];
            }
        }
        closed = !uses.empty() && std::all_of(uses.begin(),uses.end(),[](const auto& edge) { return edge.second == 2; });
        if (!triangles.empty())
            Build(0,static_cast<std::uint32_t>(triangles.size()));
    }
    std::uint32_t Build(std::uint32_t begin,std::uint32_t end) {
        const auto id = static_cast<std::uint32_t>(nodes.size());
        Node node{};
        node.begin=begin; node.end=end;
        Bounds centers;
        for (auto i=begin;i<end;++i) {
            const auto& t=triangles[i];
            node.box.Add(t.a); node.box.Add(t.b); node.box.Add(t.c);
            centers.Add(t.center);
        }
        nodes.push_back(node);
        if (end-begin <= 8)
            return id;
        const V size = centers.high-centers.low;
        const unsigned axis = size.z > std::max(size.x,size.y) ? 2U : size.y > size.x ? 1U : 0U;
        const auto mid = begin+(end-begin)/2;
        std::nth_element(triangles.begin()+begin,triangles.begin()+mid,triangles.begin()+end,
            [axis](const Triangle& a,const Triangle& b) { return Axis(a.center,axis)<Axis(b.center,axis); });
        const auto left = Build(begin,mid), right = Build(mid,end);
        nodes[id].left=left; nodes[id].right=right;
        return id;
    }
    void Closest(std::uint32_t id, V a,V b,const Bounds& bounds,V scale,Hit& hit) const {
        if (hit.distance2 == 0 || LowerBound2(bounds,nodes[id].box,scale)>=hit.distance2)
            return;
        const auto& node=nodes[id];
        if (node.left != 0) {
            const bool leftFirst = LowerBound2(bounds,nodes[node.left].box,scale) <
                                   LowerBound2(bounds,nodes[node.right].box,scale);
            Closest(leftFirst ? node.left : node.right,a,b,bounds,scale,hit);
            Closest(leftFirst ? node.right : node.left,a,b,bounds,scale,hit);
            return;
        }
        for (auto i=node.begin;i<node.end;++i) {
            const auto& t=triangles[i];
            SegmentTriangle(a,b,{t.a*scale,t.b*scale,t.c*scale,{}},hit);
            if (hit.distance2 == 0)
                break;
        }
    }
    void Count(std::uint32_t id,V p,V direction,unsigned& count,bool& ambiguous) const {
        const auto& node=nodes[id];
        if (!RayBox(p,direction,node.box))
            return;
        if (node.left != 0) {
            Count(node.left,p,direction,count,ambiguous);
            Count(node.right,p,direction,count,ambiguous);
            return;
        }
        for (auto i=node.begin;i<node.end;++i) {
            float travel;
            bool edge;
            if (RayHit(p,direction,triangles[i],travel,edge) && travel > 0) {
                ++count;
                ambiguous |= edge;
            }
        }
    }
    bool Contains(V p) const {
        const Bounds& box=nodes.front().box;
        if (p.x<=box.low.x || p.x>=box.high.x || p.y<=box.low.y || p.y>=box.high.y ||
            p.z<=box.low.z || p.z>=box.high.z)
            return false;
        for (const V d : {V{1,.347F,.711F},V{.161F,1,.453F},V{-.398F,.617F,1}}) {
            unsigned count=0;
            bool ambiguous=false;
            Count(0,p,d,count,ambiguous);
            if (!ambiguous)
                return (count%2)!=0;
        }
        return false; // Do not fabricate a solid hit if every cast hit an exact edge.
    }
};
} // namespace Asset

namespace {
std::shared_ptr<const Asset::MeshContactGeometry> Geometry(const Asset::MeshAsset& mesh) {
    // Weak association dies with the asset, and even all eight full-size cache entries are bounded.
    // Published assets are immutable; a new imported/reloaded asset gets its own cache entry.
    static std::mutex mutex;
    static std::deque<std::shared_ptr<const Asset::MeshContactGeometry>> recentlyUsed;
    const std::scoped_lock lock(mutex);
    auto geometry = mesh.gripContactCache.geometry.lock();
    if (!geometry || geometry->source != &mesh) {
        geometry = std::make_shared<const Asset::MeshContactGeometry>(mesh);
        mesh.gripContactCache.geometry = geometry;
    }
    std::erase(recentlyUsed,geometry);
    recentlyUsed.push_back(geometry);
    if (recentlyUsed.size()>maxCachedMeshes)
        recentlyUsed.pop_front();
    return geometry;
}
} // namespace

namespace Scene {
std::optional<AnimationSceneGripTarget> ResolveAnimationSceneGripTarget(
    const IEntityManager& entities, const Entity skeleton, const Entity prop, const bool preferMesh,
    Asset::IAssetManager& assets, Asset::IAssetDatabase& database) {
    if (!preferMesh) {
        if (auto primitive=ResolveAnimationScenePrimitive(entities,skeleton,prop))
            return primitive;
    }
    if (prop == kInvalidEntity || skeleton == kInvalidEntity || prop == skeleton ||
        !entities.IsAlive(prop) || !entities.IsAlive(skeleton) ||
        !entities.HasComponent<MeshComponent>(prop) ||
        !entities.HasComponent<WorldTransformComponent>(prop) ||
        !entities.HasComponent<WorldTransformComponent>(skeleton))
        return std::nullopt;
    const auto meshGuid=entities.GetComponent<MeshComponent>(prop).meshGuid;
    if (meshGuid == Asset::kInvalidAssetGuid)
        return std::nullopt;
    const auto handle=assets.Load<Asset::MeshAsset>(meshGuid,database);
    const auto* mesh=handle.TryGet();
    if (!mesh || mesh->IsSkinned() || !mesh->morphTargets.empty() || mesh->indices.empty() ||
        mesh->indices.size()/3>maxTriangles)
        return std::nullopt;
    const auto& p = entities.GetComponent<WorldTransformComponent>(prop);
    const auto& s = entities.GetComponent<WorldTransformComponent>(skeleton);
    if (!Math::IsFinite(p.worldScale) || !Math::IsFinite(s.worldScale))
        return std::nullopt;
    const auto [low,high] = std::minmax({s.worldScale.x,s.worldScale.y,s.worldScale.z});
    if (low <= 1.0e-4F || high-low>1.0e-5F*high)
        return std::nullopt;
    const V metric = V{std::abs(p.worldScale.x),std::abs(p.worldScale.y),std::abs(p.worldScale.z)}*(1.0F/high);
    if (!Math::IsFinite(metric) || std::min({metric.x,metric.y,metric.z}) <= 1.0e-6F)
        return std::nullopt;
    const V mirror{p.worldScale.x<0 ? -1.F : 1.F,p.worldScale.y<0 ? -1.F : 1.F,p.worldScale.z<0 ? -1.F : 1.F};
    V offset;
    Math::Quaternion inverseRig, rotation;
    if (!TryInverseTransformWorldPoint(s,p.worldPosition,offset) || !Math::IsFinite(offset) ||
        !Math::TryInverse(s.worldRotation,inverseRig) ||
        !Math::TryNormalize(Math::Multiply(inverseRig,p.worldRotation),rotation))
        return std::nullopt;
    const auto geometry=Geometry(*mesh);
    if (geometry->nodes.empty())
        return std::nullopt;
    AnimationSceneGripTarget target;
    target.center=offset;
    target.sourceEntity=prop;
    target.meshRevision=geometry->revision;
    const V axes[]{V{metric.x*mirror.x,0,0}, V{0,metric.y*mirror.y,0}, V{0,0,metric.z*mirror.z}};
    for (int axis=0; axis<3; ++axis) {
        const V column=Math::RotateVector(rotation,axes[axis]);
        target.meshBasis[3*axis]=column.x;
        target.meshBasis[3*axis+1]=column.y;
        target.meshBasis[3*axis+2]=column.z;
    }
    target.sampleMesh = [geometry,offset,rotation,mirror,metric](V a,V b,V* nearest) -> float {
        if (!Math::IsFinite(a) || !Math::IsFinite(b))
            return infinity;
        const auto inverse=Math::Conjugate(rotation);
        a=Math::RotateVector(inverse,a-offset)*mirror;
        b=Math::RotateVector(inverse,b-offset)*mirror;
        Bounds bounds;
        bounds.Add(a); bounds.Add(b);
        Hit hit;
        geometry->Closest(0,a,b,bounds,metric,hit);
        if (nearest)
            *nearest=offset+Math::RotateVector(rotation,hit.closest*mirror);
        const float separation=std::sqrt(hit.distance2);
        if (separation>0 && geometry->closed &&
            geometry->Contains(a*V{1/metric.x,1/metric.y,1/metric.z}))
            return -separation; // No crossing + endpoint inside means the whole segment is buried.
        return separation;
    };
    return target;
}
} // namespace Scene
} // namespace AE
