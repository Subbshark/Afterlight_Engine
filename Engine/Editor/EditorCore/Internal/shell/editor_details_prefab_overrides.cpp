// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_details.h"

#include "ae_prefab_overrides.h"
#include "editor_prefab_overrides.h"
#include "editor_prefab_source.h"
#include "prefab_instance_component.h"

#include "prism/Containers.h"
#include "prism/Controls.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace AE::Editor {
namespace {

std::string Number(const float n) {
    // Round-trip precision, without trailing decimal zeroes.
    char buffer[32];
    const auto result = std::to_chars(std::begin(buffer), std::end(buffer), n);
    return result.ec == std::errc{} ? std::string(buffer, result.ptr) : "?";
}

std::string Color(const Math::Color& c) {
    return Number(c.r) + ", " + Number(c.g) + ", " + Number(c.b);
}

struct PrefabDisplay final {
    PrefabLightSourceSnapshot snapshot;
    Asset::AssetGuid guid{};
    bool resetRejected = false;
};

struct FieldRow final {
    bool color = false;
    std::weak_ptr<prism::Label> baseline;
    std::weak_ptr<prism::Label> instance;
    std::weak_ptr<prism::Button> reset;
    std::weak_ptr<prism::Label> fieldStatus;
};

} // namespace

void EditorDetails::AddPrefabOverridesSection(const Scene::Entity entity) {
    const std::uint32_t fields = PrefabOverridesInspector().fields;
    if (fields == 0U || m_editor.m_entityDocumentActive || !m_editor.IsSealedHierarchyRow(entity)) return;
    const bool sectionMatches = MatchesFilter("Prefab Overrides");
    const bool showIntensity = (fields & AE_PREFAB_OVERRIDE_LIGHT_INTENSITY) != 0U &&
                               (sectionMatches || MatchesFilter("Light Intensity"));
    const bool showColor = (fields & AE_PREFAB_OVERRIDE_LIGHT_COLOR) != 0U &&
                           (sectionMatches || MatchesFilter("Light Color"));
    if (!showIntensity && !showColor) return;

    auto state = std::make_shared<PrefabDisplay>();
    const int category = m_grid->addCategory("Prefab Overrides");
    auto status = prism::make<prism::Label>("Checking source…", prism::FontRole::Small);
    auto source = prism::make<prism::Label>("—");
    auto refresh = prism::make<prism::Button>("", prism::Icon::Refresh, prism::ButtonStyle::Flat);
    refresh->setAccessName("Recheck prefab source");
    refresh->setTooltip("Read the saved prefab source again. Does not change the scene.");
    refresh->onClick = [state] { RequestPrefabLightRecheck(); state->resetRejected = false; };
    m_grid->addRow(category, "Source", source);
    auto statusLine = prism::hbox(4.0F);
    statusLine->add(status, prism::Slot{1.0F});
    statusLine->add(refresh);
    m_grid->addRow(category, "Status", statusLine, "Comparison uses the saved prefab source. Placement and names are excluded.");

    const auto canEdit = [this, entity] { return m_editor.CanResetPrefabLight(entity); };

    std::vector<FieldRow> display;
    const auto add = [&](const bool color, const char* label) {
        auto box = prism::vbox(1.0F);
        auto baseline = prism::make<prism::Label>("Prefab: —", prism::FontRole::Small);
        auto instance = prism::make<prism::Label>("Instance: —", prism::FontRole::Small);
        baseline->setColor(prism::ThemeColor(&prism::Theme::textDim));
        box->add(baseline);
        box->add(instance);
        auto reset = prism::make<prism::Button>("Reset", prism::Icon::None, prism::ButtonStyle::Default);
        reset->setEnabled(false);
        reset->setAccessName(std::string("Reset ") + label);
        reset->setTooltip(std::string("Restore ") + label + " from the saved prefab for this instance only. You can undo this.");
        reset->onClick = [this, state, canEdit, entity, color] {
            const auto mask = color ? AE_PREFAB_OVERRIDE_LIGHT_COLOR : AE_PREFAB_OVERRIDE_LIGHT_INTENSITY;
            if (!canEdit() || (PrefabOverridesInspector().fields & mask) == 0U) return;
            const auto field = color ? Editor::PrefabLightField::Color : Editor::PrefabLightField::Intensity;
            state->resetRejected = !m_editor.ResetPrefabLight(entity, state->guid, state->snapshot.source.fingerprint, field);
            if (state->resetRejected) {
                state->snapshot.checked = false;
            }
        };
        auto fieldStatus = prism::make<prism::Label>("", prism::FontRole::Small);
        fieldStatus->setAlign(prism::HAlign::Center);
        fieldStatus->setColor(prism::ThemeColor(&prism::Theme::textDim));
        auto action = prism::make<prism::Overlay>();
        action->setMinSize(reset->measure({1e4F, 1e4F}).x, reset->desired().y);
        action->add(reset);
        action->add(fieldStatus);
        auto comparison = prism::hbox(6.0F);
        comparison->add(box, prism::Slot{1.0F});
        comparison->add(action);
        m_grid->addRow(category, label, comparison, color ? "Linear RGB values." : "");
        display.push_back({color, baseline, instance, reset, fieldStatus});
    };
    if (showIntensity) add(false, "Intensity");
    if (showColor) add(true, "Color");

    auto row = std::make_shared<Row>();
    row->sync = [this, state, display = std::move(display), source, status, canEdit, entity, fields](const void*) {
        if (!m_editor.IsSealedHierarchyRow(entity)) return;
        auto& services = *m_editor.m_services;
        const auto& em = services.GetEntityManager();
        const auto& detail = em.GetComponent<Scene::PrefabInstanceComponent>(entity);
        auto& snapshot = state->snapshot;
        if (state->guid != detail.sourcePrefabGuid) {
            snapshot = {};
            state->guid = detail.sourcePrefabGuid;
        }
        snapshot.Poll(services, state->guid);
        const auto name = snapshot.path.filename().string();
        source->setText(name.empty() ? "—" : name);
        source->setTooltip(snapshot.path.empty() ? "" : snapshot.path.generic_string());
        const auto* live = em.HasComponent<Scene::LightComponent>(entity)
            ? &em.GetComponent<Scene::LightComponent>(entity) : nullptr;
        const auto* base = snapshot.source.rootLight ? &*snapshot.source.rootLight : nullptr;
        const auto comparison = ComparePrefabLight(detail, live, snapshot.source);
        const auto [typeMatches, fresh, intensityDiffers, colorDiffers] = comparison;
        // Keep the summary about the instance, even when Inspector search hides a row.
        const unsigned changed =
            unsigned(intensityDiffers && (fields & AE_PREFAB_OVERRIDE_LIGHT_INTENSITY) != 0U) +
            unsigned(colorDiffers && (fields & AE_PREFAB_OVERRIDE_LIGHT_COLOR) != 0U);

        std::string_view blocked;
        std::string_view reason;
        if (snapshot.source.status != PrefabSourceStatus::Ready) {
            blocked = PrefabSourceStatusText(snapshot.source.status);
            reason = "Reset requires a readable saved prefab with a supported root light.";
        } else if (!fresh) {
            blocked = "Source changed";
            reason = "The saved prefab no longer matches this instance's baseline. Comparison is read-only to protect local edits.";
        } else if (!typeMatches) {
            blocked = "Light mismatch";
            reason = "Reset requires the same root light type on the prefab and instance.";
        } else if (!detail.overrides.empty()) {
            blocked = "Read-only";
            reason = "This instance has stored overrides that this panel cannot safely edit.";
        } else if (m_editor.IsEntityLocked(entity)) {
            blocked = "Instance locked";
            reason = "Unlock this object in the editor to reset its values.";
        } else if (m_editor.m_playModeState != EditorPlayModeState::Edit) {
            blocked = "Stop Play to reset";
            reason = "Stop Play before changing the saved level.";
        } else if (!canEdit()) {
            blocked = "Reset unavailable";
            reason = "Finish the active edit and select only this prefab instance.";
        }

        for (const auto& x : display) {
            const bool differs = x.color ? colorDiffers : intensityDiffers;
            const bool resettable = differs && blocked.empty();
            if (const auto label = x.baseline.lock()) {
                const std::string text = base ? "Prefab: " + (x.color ? Color(base->color) : Number(base->intensity)) : "Prefab: —";
                if (label->text() != text) { label->setText(text); label->setTooltip(text); }
            }
            if (const auto label = x.instance.lock()) {
                const std::string text = live ? "Instance: " + (x.color ? Color(live->color) : Number(live->intensity)) : "Instance: —";
                if (label->text() != text) { label->setText(text); label->setTooltip(text); }
                label->setColor(prism::ThemeColor(differs ? &prism::Theme::textBright : &prism::Theme::textDim));
            }
            if (const auto button = x.reset.lock()) {
                button->setEnabled(resettable);
                button->setVisible(resettable);
            }
            if (const auto fieldStatus = x.fieldStatus.lock()) {
                const char* text = !typeMatches ? "—" : differs ? "Changed" : "Matches";
                fieldStatus->setText(text);
                fieldStatus->setTooltip(differs ? std::string(reason) :
                                        typeMatches ? "Matches the saved prefab value." : "");
                fieldStatus->setVisible(!resettable);
            }
        }
        if (!blocked.empty()) {
            status->setText(std::string(blocked));
            status->setTooltip(std::string(reason));
        } else if (state->resetRejected && changed != 0U) {
            status->setText("Reset not applied");
            status->setTooltip("Nothing was changed. Recheck the saved prefab and try again.");
        } else {
            status->setText(changed == 0U ? "No overrides" : changed == 1U ? "1 override" : std::to_string(changed) + " overrides");
            status->setTooltip("Counts supported root light properties only. Placement and names are excluded.");
        }
        status->setColor(prism::ThemeColor(changed != 0U ? &prism::Theme::textBright : &prism::Theme::textDim));
    };
    row->sync(nullptr);
    m_rows.push_back(std::move(row));
}

} // namespace AE::Editor
