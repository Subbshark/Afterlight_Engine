// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_details.h"

#include "editor_collision_diagnostics.h"
#include "editor_collision_inspector_registration.h"
#include "player_3d.h"
#include "prism/Controls.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

namespace AE::Editor {
namespace {

using Clock = std::chrono::steady_clock;

const char* ShapeLabel(const Scene::ColliderShapeType type) noexcept {
    switch (type) {
    case Scene::ColliderShapeType::Box: return "Box";
    case Scene::ColliderShapeType::Sphere: return "Sphere";
    case Scene::ColliderShapeType::Capsule: return "Capsule";
    case Scene::ColliderShapeType::Cylinder: return "Cylinder";
    case Scene::ColliderShapeType::ConvexHull: return "Convex hull";
    case Scene::ColliderShapeType::Compound: return "Compound";
    case Scene::ColliderShapeType::Heightfield: return "Heightfield";
    }
    return "Unknown shape";
}

const char* BodyLabel(const CollisionBodySnapshot& body) noexcept {
    switch (body.state) {
    case CollisionShapeState::Missing: return body.area ? "Overlap only" : "No collider";
    case CollisionShapeState::Enabled: return "Collider enabled";
    case CollisionShapeState::Disabled: return "Collider disabled";
    case CollisionShapeState::Invalid: return "Invalid collider";
    case CollisionShapeState::Removed: return "Out of physics world";
    case CollisionShapeState::NoWorldPose: return "No world pose";
    }
    return "Unavailable";
}

std::string Bits(const std::uint32_t value) {
    char buf[8]{};
    const auto result = std::to_chars(buf, buf + sizeof(buf), value, 16);
    return "0x" + std::string(buf, result.ptr);
}

enum Field : std::size_t { Body, Source, Shape, Layer, Mask, Area, Player, Pair, PlayerMask, ObjectMask, Count };

struct DiagnosticRow final {
    const char* label;
    const char* tooltip;
};

constexpr std::array<DiagnosticRow, Count> kRows{{
    {"Status", "Read-only authoring and participation checks. Use the existing Show Collision viewport guide for geometry."},
    {"Shape source", "A character uses its own collider or a direct Collider3D child, not a visible model child. Editor Play only means the host added a temporary capsule that is not saved."},
    {"Shape", "The resolved collider shape. This is not a contact or geometry test."},
    {"Layer bits", "Layer bit field on the resolved collider. Edit it in the existing collision properties."},
    {"Mask bits", "Mask bit field on the resolved collider. Edit it in the existing collision properties."},
    {"Area3D", "Overlap is separate from solid collision. Monitoring and monitorable are shown independently."},
    {"Player", "Edit: level's current Play candidate. Play: current possessed player."},
    {"Layer check", "Both masks must accept the other layer. This does not test contact, geometry, or a cooked build."},
    {"Player mask", "Does the player's mask accept the selected collider's layer?"},
    {"Object mask", "Does the selected collider's mask accept the player's layer?"},
}};

} // namespace

void EditorDetails::AddCollisionInspector(const Scene::Entity entity) {
    if (!CollisionInspectorOwner() || m_editor.m_entityDocumentActive) return;
    const bool showAll = MatchesFilter("Collision Inspector");
    std::array<prism::Ref<prism::Label>, Count> values{};
    int category = -1;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (!showAll && !MatchesFilter(kRows[i].label)) continue;
        if (category < 0) category = m_grid->addCategory("Collision Inspector");
        values[i] = prism::make<prism::Label>("—", prism::FontRole::Small);
        m_grid->addRow(category, kRows[i].label, values[i], kRows[i].tooltip);
    }
    if (category < 0) return;

    auto row = std::make_shared<Row>();
    row->sync = [this, entity, values = std::move(values), next = Clock::time_point{}](const void*) mutable {
        const auto now = Clock::now();
        if (now < next || !m_editor.IsDocumentEntity(entity)) return;
        // Read only the selected collider and one player. Do not scan pairs or cook geometry.
        next = now + std::chrono::milliseconds(180);
        auto& services = *m_editor.m_services;
        auto& em = services.GetEntityManager();
        auto& graph = services.GetSceneGraph();
        const bool playing = m_editor.m_playModeState != EditorPlayModeState::Edit;
        const auto temp = playing && m_editor.m_playModeSession ? m_editor.m_playModeSession->editorPlayCapsule
                                                               : Scene::kInvalidEntity;
        const auto selected = ReadCollisionBody(em, graph, entity, temp);
        const auto set = [&values](const Field field, std::string text, const bool quiet = false) {
            if (const auto& label = values[field]) {
                if (label->text() != text) label->setText(text);
                const std::string tip = text + "\n" + kRows[field].tooltip;
                if (label->tooltip() != tip) label->setTooltip(tip);
                label->setColor(quiet ? &prism::Theme::textDim : &prism::Theme::textBright);
            }
        };
        const bool hasCollider = selected.owner != Scene::kInvalidEntity;
        set(Body, BodyLabel(selected));
        set(Source, !hasCollider ? "—" : selected.editorPlayCapsuleAdded ? "Editor Play only" :
            selected.owner == entity ? "On selected object" : m_editor.GetEntityDisplayLabel(selected.owner) + " (child)",
            !hasCollider);
        set(Shape, hasCollider ? ShapeLabel(selected.shape) : "—", !hasCollider);
        set(Layer, hasCollider ? Bits(selected.layer) : "—", !hasCollider);
        set(Mask, hasCollider ? Bits(selected.mask) : "—", !hasCollider);
        set(Area, !selected.area ? "None" : selected.areaMonitoring ?
            (selected.areaMonitorable ? "Monitoring + detectable" : "Monitoring only") :
            (selected.areaMonitorable ? "Detectable only" : "Disabled"), !selected.area);

        const auto candidate = playing ? Scene::ResolvePossessedPlayer(em) : Scene::ResolvePlayCharacter(em);
        const bool playerInLevel = candidate != Scene::kInvalidEntity && m_editor.IsDocumentEntity(candidate);
        set(Player, playerInLevel ? m_editor.GetEntityDisplayLabel(candidate) : "No player resolved", !playerInLevel);
        const auto player = playerInLevel ? ReadCollisionBody(em, graph, candidate, temp) : CollisionBodySnapshot{};
        const bool sameBody = playerInLevel && (candidate == entity ||
            (hasCollider && selected.owner == player.owner));
        if (!playerInLevel || sameBody || selected.state != CollisionShapeState::Enabled ||
            player.state != CollisionShapeState::Enabled) {
            set(Pair, !playerInLevel ? "No comparison" : sameBody ? "Selected player" :
                selected.state != CollisionShapeState::Enabled ? "No active object collider" : "No active player collider", true);
            set(PlayerMask, "—", true);
            set(ObjectMask, "—", true);
            return;
        }
        const auto pair = CompareCollisionLayers(player, selected);
        set(Pair, pair.Compatible() ? "Layers compatible" : "Layers reject pair");
        set(PlayerMask, pair.firstAcceptsSecond ? "Accepts" : "Excludes");
        set(ObjectMask, pair.secondAcceptsFirst ? "Accepts" : "Excludes");
    };
    row->sync(nullptr);
    m_rows.push_back(std::move(row));
}

} // namespace AE::Editor
