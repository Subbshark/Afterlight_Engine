// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "editor_blueprint_panel.h"

#include "character_controller_component.h"
#include "player_3d.h"
#include "gameplay_input.h"

#include "editor_fit_width.h"

#include "blueprint_nodes.h"
#include "Input/blueprint_input_events.h"
#include "Level/blueprint_level_nodes.h"
#include "level_blueprint_component.h"
#include "interaction_area_3d.h"
#include "scene_root.h"
#include "blueprint_graph_lowering.h"
#include "blueprint_object_host.h"
#include "asset_guid.h"
#include "input_map_document.h"
#include "input_names.h"
#include "ae_file_envelope.h"
#include "widget_blueprint_asset.h"
#include "i_entity_manager.h"
#include "i_file_system.h"
#include "i_project_file_index.h"
#include "name_component.h"
#include "scene_object_registry.h"
#include "scene_object_type.h"
#include "script_component.h"

#include "prism/Application.h"
#include "prism/Containers.h"
#include "prism/Layouts.h"
#include "prism/Controls.h"
#include "prism/Menu.h"
#include "prism/TextInput.h"
#include "prism/Theme.h"
#include "prism/Views.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace AE::Editor {
namespace {

using T = Asset::BlueprintPinType;
using PT = prism::BlueprintPinType;
using Role = Asset::BlueprintNodeRole;

[[nodiscard]] PT ToPrism(const T type) {
    switch (type) {
        case T::Exec: return PT::Exec;
        case T::Bool: return PT::Bool;
        case T::Int: return PT::Int;
        case T::Float: return PT::Float;
        case T::Vector: return PT::Vector;
        case T::String: return PT::String;
        case T::Object: return PT::Object;
        case T::ObjectArray:
        case T::IntArray:
        case T::FloatArray:
        case T::StringArray: return PT::Array;
    }
    return PT::Float;
}

[[nodiscard]] T FromPrism(const PT type) {
    switch (type) {
        case PT::Bool: return T::Bool;
        case PT::Int: return T::Int;
        case PT::Vector:
        case PT::Color: return T::Vector;
        case PT::String:
        case PT::Name: return T::String;
        case PT::Object: return T::Object;
        default: return T::Float;
    }
}

[[nodiscard]] prism::BlueprintNodeCategory CategoryOf(const Asset::BlueprintNodeType& type) {
    switch (type.role) {
        case Role::Event: return prism::BlueprintNodeCategory::Event;
        case Role::Pure: return prism::BlueprintNodeCategory::PureMath;
        case Role::GetVariable:
        case Role::SetVariable: return prism::BlueprintNodeCategory::Variable;
        case Role::Action: return prism::BlueprintNodeCategory::Function;
        default: return prism::BlueprintNodeCategory::Flow;
    }
}

/// A graph node of `type` (for Get / Set, of `variable`), pins as the engine defines them.
[[nodiscard]] prism::BlueprintNode MakeNode(const Asset::BlueprintNodeType& type, const Asset::BlueprintAsset& blueprint,
                                               const std::string& variable) {
    prism::BlueprintNode node;
    node.category = CategoryOf(type);
    node.tooltip = type.tooltip;
    node.typeKey = type.key;
    // Bind world and input glyphs to the catalogue key, not the display label (which can change).
    using Icon = prism::Icon;
    if (type.key == Asset::kLevelReferenceNode) node.icon = Icon::Cube;
    else if (type.key == Asset::kLevelInteractNode) node.icon = Icon::NodeToggle;
    else if (type.key == "event_level_start") node.icon = Icon::NodeFlag;
    else if (type.key == "event_timer" || type.key == "set_timer" || type.key == "clear_timer") node.icon = Icon::NodeTimer;
    else if (type.key == "set_variable") node.icon = Icon::NodeSlider;
    else if (const auto* input = Asset::FindBlueprintInputNode(type.key)) node.icon = input->keyboard ? Icon::NodeInput : Icon::EventGraph;
    if (type.role == Role::GetVariable) {
        node.title = variable;
        node.style = prism::BlueprintNodeStyle::Compact;
    } else if (type.role == Role::SetVariable) {
        node.title = "Set " + variable;
    } else {
        node.title = type.title;
        const std::size_t bar = type.category.find('|');
        node.subtitle = bar == std::string::npos ? type.category : type.category.substr(bar + 1U);
    }
    Asset::BlueprintNode probe;
    probe.type = type.key;
    probe.variable = variable;
    const Asset::BlueprintNodePins pins = Asset::ResolveBlueprintNodePins(blueprint, probe);
    const auto pinOf = [](const Asset::BlueprintPinSpec& spec, const prism::BlueprintPinKind kind) {
        prism::BlueprintPin pin;
        pin.name = spec.type == T::Exec && spec.name.empty() ? std::string("Exec") : spec.name;
        pin.hideLabel = spec.type == T::Exec && spec.name.empty();
        pin.type = ToPrism(spec.type);
        // A colour is picked, not typed: the colour picker for a Vector named for a colour.
        if (spec.type == T::Vector && (spec.name == "Color" || spec.name == "Colour" || spec.name == "Tint")) {
            pin.type = PT::Color;
        }
        pin.kind = kind;
        pin.defaultValue = kind == prism::BlueprintPinKind::Input ? spec.defaultText : std::string{};
        // Text and numbers keep their box even when cleared, so they can always be typed into.
        pin.editable = kind == prism::BlueprintPinKind::Input && spec.type != T::Exec && spec.type != T::Object && !Asset::IsBlueprintArrayType(spec.type);
        return pin;
    };
    for (const Asset::BlueprintPinSpec& spec : pins.inputs) {
        auto pin = pinOf(spec, prism::BlueprintPinKind::Input);
        if (type.key == "open_level" && spec.name == "Level") {
            pin.valuePlaceholder = "Choose saved level...";
        }
        node.inputs.push_back(std::move(pin));
    }
    for (const Asset::BlueprintPinSpec& spec : pins.outputs) {
        node.outputs.push_back(pinOf(spec, prism::BlueprintPinKind::Output));
    }
    if (type.role == Role::GetVariable && !node.outputs.empty()) {
        node.outputs.front().hideLabel = true;
    }
    return node;
}

[[nodiscard]] prism::Color ColorOf(const std::uint32_t rgba) {
    return prism::Color(static_cast<std::uint8_t>(rgba >> 24U), static_cast<std::uint8_t>(rgba >> 16U), static_cast<std::uint8_t>(rgba >> 8U),
                        static_cast<std::uint8_t>(rgba));
}

[[nodiscard]] std::uint32_t RgbaOf(const prism::Color c) {
    return (static_cast<std::uint32_t>(c.r) << 24U) | (static_cast<std::uint32_t>(c.g) << 16U) | (static_cast<std::uint32_t>(c.b) << 8U) |
           static_cast<std::uint32_t>(c.a);
}

[[nodiscard]] const char* TypeName(const PT type) {
    switch (type) {
        case PT::Bool: return "Bool";
        case PT::Int: return "Int";
        case PT::Vector:
        case PT::Color: return "Vector";
        case PT::String:
        case PT::Name: return "String";
        case PT::Object: return "Object";
        case PT::Array: return "Array";
        default: return "Float";
    }
}

/// The kinds of widget a UI node acts on (empty: not a UI node, or any widget).
[[nodiscard]] std::vector<WidgetKind> WidgetKindsFor(const std::string& key) {
    using K = WidgetKind;
    if (key == "ui_set_text" || key == "ui_get_text") return {K::Text, K::TextBox, K::Button};
    if (key == "ui_on_clicked") return {K::Button};
    if (key == "ui_on_committed") return {K::TextBox};
    if (key == "ui_on_changed") return {K::Slider, K::CheckBox, K::ComboBox};
    if (key == "ui_set_percent" || key == "ui_get_value") return {K::ProgressBar, K::Slider};
    if (key == "ui_is_checked" || key == "ui_set_checked") return {K::CheckBox};
    if (key == "ui_get_selected_option" || key == "ui_get_selected_index" || key == "ui_set_selected_index" || key == "ui_add_option")
        return {K::ComboBox};
    if (key == "ui_show_screen") return {K::Canvas};
    if (key == "ui_on_hovered" || key == "ui_on_unhovered" || key == "ui_is_hovered") return {K::Button};
    if (key == "ui_set_font_size") return {K::Text};
    if (key == "ui_set_opacity") return {K::Text, K::Image};
    return {};
}

[[nodiscard]] bool IsWidgetNode(const std::string& key) {
    return key == "ui_set_visibility" || key == "ui_set_color" || key == "ui_set_position" || key == "ui_set_size" ||
           key == "ui_get_position" || key == "ui_get_size" || key == "ui_play_animation" || key == "ui_stop_animation" ||
           !WidgetKindsFor(key).empty();
}

/// A node whose first value input is one of a fixed set of words, offered as a dropdown.
[[nodiscard]] std::vector<std::string> FixedChoicesFor(const std::string& key) {
    if (key == "ragdoll_set_mode") return {"Kinematic", "Active", "Simulating", "BlendingOut"};
    if (key == "ragdoll_set_reaction" || key == "ragdoll_get_reaction") {
        return {"StaggerImpulse", "FallImpulse", "FallLandingSpeed", "StaggerPeak",
                "StaggerRise", "StaggerDecay", "StaggerFallTilt"};
    }
    return {};
}

/// The node's widget input: its first input that is not an exec pin.
[[nodiscard]] int WidgetPinOf(const prism::BlueprintNode& node) {
    for (int i = 0; i < static_cast<int>(node.inputs.size()); ++i) {
        if (node.inputs[static_cast<std::size_t>(i)].type != PT::Exec) {
            return i;
        }
    }
    return -1;
}

} // namespace

struct EditorBlueprintPanel::PendingOpen final {
    std::string path;
    Scene::Entity target = Scene::kInvalidEntity;
    std::mutex mutex;
    Asset::BlueprintAsset blueprint;
    bool succeeded = false;
    bool widgetGraph = false;
    bool cancelled = false;
    std::string error;
    std::atomic_bool finished{false};
};

EditorBlueprintPanel::EditorBlueprintPanel(Editor& editor) : m_editor(editor) {}

EditorBlueprintPanel::~EditorBlueprintPanel() {
    if (m_loadSession != 0U) {
        m_editor.GetLoadingManager().CancelSession(m_loadSession);
        m_loadSession = 0U;
    }
    m_pendingOpen.reset();
}

std::string EditorBlueprintPanel::NodeKey(const prism::BlueprintNode& node) {
    static const std::map<std::string, std::string> byTitle = [] {
        std::map<std::string, std::string> out;
        for (const Asset::BlueprintNodeType& type : Asset::GetBlueprintNodeTypes()) {
            out[type.title] = type.key;
        }
        return out;
    }();
    const auto found = byTitle.find(node.title);
    return found == byTitle.end() ? std::string{} : found->second;
}

std::vector<std::string> EditorBlueprintPanel::WidgetChoices(const std::string& key) const {
    std::vector<std::string> names;
    if (!widgetsProvider || !IsWidgetNode(key)) {
        return names;
    }
    const std::vector<WidgetKind> kinds = WidgetKindsFor(key);
    for (const auto& [name, kind] : widgetsProvider()) {
        const bool screen = kind == WidgetKind::Canvas;
        const bool wantsScreen = key == "ui_show_screen";
        if (screen != wantsScreen || (!kinds.empty() && std::find(kinds.begin(), kinds.end(), kind) == kinds.end())) {
            continue;
        }
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            names.push_back(name);
        }
    }
    return names;
}

prism::Ref<prism::Widget> EditorBlueprintPanel::Build() {
    // A rebuilt window keeps the open Blueprint: what the old graph held (unsaved edits too),
    // else the file itself. A fresh graph alone would show it empty.
    std::optional<Asset::BlueprintAsset> keep;
    if (IsOpen()) {
        if (m_graph) {
            keep = FromGraph();
        } else if (m_loadedDocument.has_value()) {
            keep = *m_loadedDocument;
        }
    }
    const bool keepDirty = m_dirty;
    const auto pinStyle = m_graph ? m_graph->pinStyle() : prism::BlueprintPinStyle::Classic;
    m_graph = prism::make<prism::BlueprintGraph>();
    m_graph->setPinStyle(pinStyle);
    // PRISM's whole blueprint design: its toolbar, minimap, comment boxes, watermark, shortcuts and
    // its own undo. The host owns the file and the compiler.
    prism::BlueprintGraph::Features features;
    features.toolbar = false;   // Compile, Save, Find, Diff, Simulate: the Entity Editor's own rows
    features.crumbs = false;   // one graph type here; no switching to the demo presets
    features.minimap = true;
    features.watermark = true;
    features.shortcuts = true;
    features.history = true;
    features.comments = true;
    m_graph->setFeatures(features);
    m_graph->setPreset(prism::BlueprintGraphPreset::EventBlueprint);   // not PRISM's demo Widget Blueprint
    m_graph->setWatermark(m_levelGraph ? "Level Blueprint" : "Blueprint Class", "Event Graph",
                          m_levelGraph ? prism::Icon::Blueprint : prism::Icon::BlueprintClass);
    m_graph->clear();
    m_graph->setNodeLibrary(Library());
    // A widget pin lists the widget's own widgets of the kind the node acts on.
    m_graph->pinChoices = [this](const prism::BlueprintNode& node, const int pin) -> std::vector<std::string> {
        // An Anim node's Parameter pin lists the entity's Animation Graph parameters.
        const std::string key = NodeKey(node);
        if (key == "open_level" && pin >= 0 && pin < static_cast<int>(node.inputs.size()) &&
            node.inputs[static_cast<std::size_t>(pin)].name == "Level") {
            return SavedLevelChoices();
        }
        if (animParametersProvider && key.rfind("anim_", 0U) == 0U && pin >= 0 &&
            pin < static_cast<int>(node.inputs.size()) && node.inputs[static_cast<std::size_t>(pin)].name == "Parameter") {
            return animParametersProvider();
        }
        if (pin != WidgetPinOf(node)) return {};
        if (Asset::FindBlueprintInputNode(key)) return InputEventChoices(key);
        return WidgetChoices(key);
    };
    m_graph->canConnectHook = [this](int, int, int to, int, std::string* why) {
        const auto* node = m_graph->findNode(to);
        if (!node) return true;
        if (NodeKey(*node) == Asset::kLevelReferenceNode) {
            if (why) *why = "Choose the object in the Outliner";
            return false;
        }
        if (m_levelGraph && NodeKey(*node) == "event_timer") {
            if (why) *why = "Choose a timer name on the event node";
            return false;
        }
        if (!Asset::FindBlueprintInputNode(NodeKey(*node))) return true;
        if (why) *why = "Choose an Action or Key on the event node";
        return false;
    };
    m_graph->onSpawn = [this](const prism::BlueprintNodeSpec& spec, const prism::Vec2 world) {
        if (m_levelGraph && spec.name == "Add Reference to Selected Object") return SpawnLevelReference(world);
        if (m_levelGraph && spec.name == Asset::kAddLevelInteractLabel) return SpawnLevelReference(world, true);
        return m_graph->spawnNode(spec, world);
    };
    m_graph->onSelectionChanged = [this](const std::vector<int>&) { m_sideDirty = true; };
    m_graph->onSaveRequested = [this] { static_cast<void>(Save()); };
    m_graph->onCompileRequested = [this] { Compile(); };
    m_graph->onCommit = [this](const std::string&) {
        if (!m_loading) {
            m_dirty = true;
            m_graph->clearCompileResult();
        }
    };
    m_graph->onChanged = [this] {
        if (!m_loading) {
            m_dirty = true;
            m_sideDirty = true;
            if (m_levelGraph) static_cast<void>(ApplyLevelEdits());
        }
    };

    if (keep) {
        if (m_widgetGraph) {
            m_graph->setWatermark("Widget Blueprint", "UI graph", prism::Icon::BlueprintClass);
        }
        LoadIntoGraph(*keep);
        m_dirty = keepDirty;
    }
    m_side = prism::make<prism::ScrollBox>();
    m_sidePanel = m_side;
    RebuildSide();
    return m_graph;
}

std::vector<prism::BlueprintNodeSpec> EditorBlueprintPanel::Library() const {
    // The engine's palette, then a Get and a Set for each variable.
    std::vector<prism::BlueprintNodeSpec> library;
    const Asset::BlueprintAsset blueprint = m_graph ? FromGraph() : Asset::BlueprintAsset{};
    // Only what belongs in this graph: a widget's controls in a widget's graph, an object's
    // movement and physics in an object's, and nothing the object lacks the component for.
    const Asset::BlueprintGraphKind graphKind =
        m_widgetGraph ? Asset::BlueprintGraphKind::Widget : Asset::BlueprintGraphKind::Object;
    for (const Asset::BlueprintNodeType& type : Asset::GetBlueprintNodeTypes()) {
        if (type.role == Role::GetVariable || type.role == Role::SetVariable) {
            continue;
        }
        if (m_levelGraph ? !Asset::IsLevelBlueprintNode(type.key) :
            (!Asset::IsBlueprintNodeForGraph(type, graphKind) || (!type.needs.empty() && hasComponent && !hasComponent(type.needs)))) {
            continue;
        }
        prism::BlueprintNodeSpec spec;
        spec.category = type.category;
        spec.name = type.title;
        spec.keywords = type.keywords + " " + type.tooltip;
        spec.make = [this, &type, blueprint] {
            prism::BlueprintNode node = MakeNode(type, blueprint, {});
            // A UI node starts on the first widget it can act on, not a placeholder name.
            const std::vector<std::string> widgets = WidgetChoices(type.key);
            const int pin = WidgetPinOf(node);
            if (!widgets.empty() && pin >= 0 && IsWidgetNode(type.key)) {
                const std::string& current = node.inputs[static_cast<std::size_t>(pin)].defaultValue;
                if (std::find(widgets.begin(), widgets.end(), current) == widgets.end()) {
                    node.inputs[static_cast<std::size_t>(pin)].defaultValue = widgets.front();
                }
            }
            return node;
        };
        library.push_back(std::move(spec));
    }
    if (widgetsProvider) {
        // Widgets, one sub-category each: its events and calls, already pointed at it by name.
        using K = WidgetKind;
        const auto keysFor = [](const K kind) -> std::vector<const char*> {
            switch (kind) {
                case K::Button: return {"ui_on_clicked", "ui_set_visibility", "ui_set_color"};
                case K::Text: return {"ui_set_text", "ui_get_text", "ui_set_color", "ui_set_visibility"};
                case K::Image:
                case K::Border: return {"ui_set_color", "ui_set_visibility"};
                case K::ProgressBar: return {"ui_set_percent", "ui_get_value", "ui_set_visibility"};
                case K::Slider: return {"ui_on_changed", "ui_get_value", "ui_set_percent", "ui_set_visibility"};
                case K::CheckBox: return {"ui_on_changed", "ui_is_checked", "ui_set_checked", "ui_set_visibility"};
                case K::TextBox: return {"ui_on_committed", "ui_get_text", "ui_set_text", "ui_set_visibility"};
                case K::ComboBox:
                    return {"ui_on_changed", "ui_get_selected_option", "ui_get_selected_index", "ui_set_selected_index", "ui_add_option",
                            "ui_set_visibility"};
                case K::Canvas: return {"ui_show_screen"};
                default: return {"ui_set_visibility"};
            }
        };
        for (const auto& [name, kind] : widgetsProvider()) {
            for (const char* key : keysFor(kind)) {
                const Asset::BlueprintNodeType* const type = Asset::FindBlueprintNodeType(key);
                if (type == nullptr) {
                    continue;
                }
                prism::BlueprintNodeSpec spec;
                spec.category = std::string("Widgets|") + name;
                spec.name = type->title + " (" + name + ")";
                spec.keywords = name + " " + WidgetKindLabel(kind) + " " + type->keywords;
                spec.make = [type, blueprint, name = name] {
                    prism::BlueprintNode node = MakeNode(*type, blueprint, {});
                    // The widget pin is the first that is not an exec pin.
                    for (prism::BlueprintPin& pin : node.inputs) {
                        if (pin.type != PT::Exec) {
                            pin.defaultValue = name;
                            break;
                        }
                    }
                    return node;
                };
                library.push_back(std::move(spec));
            }
        }
    }
    if (m_graph) {
        const Asset::BlueprintNodeType* const get = Asset::FindBlueprintNodeType("get_variable");
        const Asset::BlueprintNodeType* const set = Asset::FindBlueprintNodeType("set_variable");
        for (const prism::BlueprintVariable& variable : m_graph->variables()) {
            const std::string name = variable.name;
            library.push_back(prism::BlueprintNodeSpec{"Variables", "Get " + name, "variable read",
                                                       [get, blueprint, name] { return MakeNode(*get, blueprint, name); }});
            library.push_back(prism::BlueprintNodeSpec{"Variables", "Set " + name, "variable write assign",
                                                       [set, blueprint, name] { return MakeNode(*set, blueprint, name); }});
        }
    }
    return library;
}

Asset::BlueprintAsset EditorBlueprintPanel::FromGraph() const {
    Asset::BlueprintAsset out;
    out.parentKind = ParentKind();
    if (!m_graph) {
        return out;
    }
    for (const prism::BlueprintVariable& variable : m_graph->variables()) {
        // An array's item type lives beside the graph (the graph knows only "Array").
        const auto array = m_arrayTypes.find(variable.name);
        const T type = variable.type == PT::Array ? (array != m_arrayTypes.end() ? array->second : T::ObjectArray) : FromPrism(variable.type);
        out.variables.push_back(Asset::BlueprintVariable{variable.name, type, variable.value, m_exposed.contains(variable.name)});
    }
    std::map<std::string, std::string> byTitle;
    for (const Asset::BlueprintNodeType& type : Asset::GetBlueprintNodeTypes()) {
        byTitle[type.title] = type.key;
    }
    std::set<int> kept;
    for (const prism::BlueprintNode& n : m_graph->nodes()) {
        Asset::BlueprintNode node;
        node.id = static_cast<std::uint32_t>(n.id);
        node.x = n.pos.x;
        node.y = n.pos.y;
        if (n.category == prism::BlueprintNodeCategory::Variable) {
            const bool setter = n.typeKey == "set_variable" || (n.typeKey.empty() && n.title.rfind("Set ", 0U) == 0U);
            node.type = setter ? "set_variable" : "get_variable";
            // Which variable: the pin named after it (the title may have been renamed).
            const std::vector<prism::BlueprintPin>& pins = setter ? n.inputs : n.outputs;
            const auto named = std::find_if(pins.begin(), pins.end(), [](const prism::BlueprintPin& p) { return p.type != PT::Exec; });
            node.variable = named != pins.end() && !named->name.empty() ? named->name : (setter ? n.title.substr(4U) : n.title);
        } else if (!n.typeKey.empty() && Asset::FindBlueprintNodeType(n.typeKey) != nullptr) {
            // The catalogue key the node was made with: renaming the node never loses it.
            node.type = n.typeKey;
        } else if (const auto found = byTitle.find(n.title); found != byTitle.end()) {
            node.type = found->second;
        } else {
            continue;   // not one of the engine's (a reroute knot): not saved
        }
        if (node.type == Asset::kLevelReferenceNode || node.type == Asset::kLevelInteractNode) {
            node.variable = n.hostBinding;
            node.inputValues.push_back(n.subtitle);
        } else {
            for (const prism::BlueprintPin& pin : n.inputs) node.inputValues.push_back(pin.defaultValue);
        }
        kept.insert(n.id);
        out.nodes.push_back(std::move(node));
    }
    for (const prism::BlueprintWire& w : m_graph->wires()) {
        if (kept.contains(w.fromNodeId) && kept.contains(w.toNodeId)) {
            out.wires.push_back(Asset::BlueprintWire{static_cast<std::uint32_t>(w.fromNodeId), static_cast<std::uint32_t>(w.fromPinIndex),
                                                        static_cast<std::uint32_t>(w.toNodeId), static_cast<std::uint32_t>(w.toPinIndex)});
        }
    }
    for (const prism::BlueprintComment& c : m_graph->comments()) {
        out.comments.push_back(Asset::BlueprintComment{c.title, c.bounds.x, c.bounds.y, c.bounds.w, c.bounds.h, RgbaOf(c.color)});
    }
    return out;
}

void EditorBlueprintPanel::LoadIntoGraph(const Asset::BlueprintAsset& blueprint) {
    if (!m_graph) {
        return;
    }
    m_loadedDocument.reset();
    m_loading = true;
    m_graph->clear();
    m_exposed.clear();
    m_arrayTypes.clear();
    for (const Asset::BlueprintVariable& variable : blueprint.variables) {
        static_cast<void>(m_graph->addVariable(variable.name, ToPrism(variable.type), variable.defaultText));
        if (variable.exposed) {
            m_exposed.insert(variable.name);
        }
        if (Asset::IsBlueprintArrayType(variable.type)) {
            m_arrayTypes[variable.name] = variable.type;
        }
    }
    for (const Asset::BlueprintNode& node : blueprint.nodes) {
        const Asset::BlueprintNodeType* const type = Asset::FindBlueprintNodeType(node.type);
        if (type == nullptr) {
            continue;
        }
        prism::BlueprintNode shown = MakeNode(*type, blueprint, node.variable);
        shown.id = static_cast<int>(node.id);
        shown.pos = prism::Vec2{node.x, node.y};
        // As saved, empty included: a value cleared on purpose stays cleared.
        for (std::size_t i = 0U; i < shown.inputs.size() && i < node.inputValues.size(); ++i) {
            if (shown.inputs[i].type != PT::Exec) {
                shown.inputs[i].defaultValue = node.inputValues[i];
            }
        }
        if (m_levelGraph && (node.type == Asset::kLevelReferenceNode || node.type == Asset::kLevelInteractNode)) {
            const auto& em = m_editor.m_services->GetEntityManager();
            const auto target = Scene::ResolveLevelBlueprintReference(em, m_target, node.variable);
            const bool interaction = node.type == Asset::kLevelInteractNode;
            const bool missing = target == Scene::kInvalidEntity ||
                (interaction && !em.HasComponent<Scene::InteractionArea3DComponent>(target));
            shown.hostBinding = node.variable;
            shown.title = interaction ? (missing ? "On Interact (Missing Area)" : "On Interact")
                                      : (missing ? "Missing Object" : "Level Object");
            shown.subtitle = node.inputValues.empty() ? "Object reference" : node.inputValues.front();
        }
        m_graph->addNode(shown);
    }
    for (const Asset::BlueprintWire& wire : blueprint.wires) {
        const prism::BlueprintNode* const from = m_graph->findNode(static_cast<int>(wire.fromNode));
        if (from == nullptr || wire.fromPin >= from->outputs.size()) {
            continue;
        }
        m_graph->connectPins(static_cast<int>(wire.fromNode), static_cast<int>(wire.fromPin), static_cast<int>(wire.toNode),
                             static_cast<int>(wire.toPin), from->outputs[wire.fromPin].type);
    }
    for (const Asset::BlueprintComment& comment : blueprint.comments) {
        prism::BlueprintComment box;
        box.title = comment.title;
        box.bounds = prism::Rect{comment.x, comment.y, comment.width, comment.height};
        box.color = ColorOf(comment.color);
        m_graph->addComment(box);
    }
    m_graph->setNodeLibrary(Library());
    m_graph->clearCompileResult();
    m_graph->commit("Open");
    m_graph->frameAll();
    m_loading = false;
    m_dirty = false;
    m_sideDirty = true;
}

std::string EditorBlueprintPanel::ParentKind() const {
    if (m_levelGraph) return std::string(Asset::kLevelBlueprintKind);
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    if (m_target == Scene::kInvalidEntity || !em.IsAlive(m_target)) {
        return "Object3D";
    }
    const Scene::Objects::SceneObjectDescriptor* const descriptor =
        Scene::Objects::FindSceneObjectDescriptor(Scene::ResolveSceneObjectKind(em, m_target));
    return descriptor != nullptr ? std::string(descriptor->displayName) : std::string("Object3D");
}

std::string EditorBlueprintPanel::ProjectPath(const std::filesystem::path& absolute) const {
    // The project root is the VFS's root mount: what a probe path resolves under.
    const std::filesystem::path probe = m_editor.m_services->GetFileSystem().ResolveRealPath("ae_root_probe");
    std::error_code error;
    if (!probe.empty()) {
        const std::filesystem::path root = std::filesystem::weakly_canonical(probe.parent_path(), error);
        const std::filesystem::path relative = std::filesystem::weakly_canonical(absolute, error).lexically_relative(root);
        if (!relative.empty() && *relative.begin() != "..") {
            return relative.generic_string();
        }
    }
    const std::filesystem::path content = m_editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
    const std::filesystem::path relative = absolute.lexically_relative(content.parent_path());
    return relative.empty() || *relative.begin() == ".." ? absolute.filename().generic_string() : relative.generic_string();
}

std::filesystem::path EditorBlueprintPanel::ResolveLevelContentFile(const std::filesystem::path& content,
                                                                    const std::filesystem::path& relative) {
    if (content.empty() || relative.empty() || relative.has_root_path() || (relative.extension() != ".aebp" && relative.extension() != ".albp")) return {};
    for (const auto& part : relative) {
        if (part.empty() || part == "." || part == "..") return {};
    }
    std::error_code ec;
    const auto root = std::filesystem::canonical(content, ec);
    if (ec) return {};
    auto parent = std::filesystem::canonical(root / relative.parent_path(), ec);
    if (ec || !std::filesystem::is_directory(parent, ec) || ec) return {};
    const auto inside = parent.lexically_relative(root);
    if (inside.empty() || *inside.begin() == "..") return {};
    auto target = parent / relative.filename();
    const bool symlink = std::filesystem::is_symlink(target, ec);
    if (symlink || (ec && ec != std::errc::no_such_file_or_directory)) return {};
    return target;
}

bool EditorBlueprintPanel::SaveLevelContentFiles(Editor& editor) {
    auto& em = editor.m_services->GetEntityManager();
    const auto root = editor.GetDocumentSceneRoot();
    if (!em.IsAlive(root) || !em.HasComponent<Scene::LevelBlueprintComponent>(root)) return true;
    const auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(root);
    const auto content = editor.m_services->GetProjectFileIndex().GetSnapshot().contentRoot;
    for (std::size_t i = 0; i < level.GraphCount(); ++i) {
        if (level.ContentPath(i).empty()) continue; // old embedded-only levels
        const auto target = ResolveLevelContentFile(content, level.ContentPath(i));
        const auto graph = Asset::ParseBlueprintAsset(level.Graph(i));
        if (target.empty() || !graph || graph->parentKind != Asset::kLevelBlueprintKind) return false;
        std::error_code ec;
        if (std::filesystem::exists(target, ec)) {
            Asset::BlueprintAsset existing;
            if (!Asset::LoadBlueprintAsset(target, existing) || existing.parentKind != Asset::kLevelBlueprintKind) return false;
            if (Asset::SerializeBlueprintAsset(existing) == level.Graph(i)) continue;
        }
        if (ec || !Asset::SaveBlueprintAsset(*graph, target)) return false;
    }
    return true;
}

bool EditorBlueprintPanel::OpenLevel(const Scene::Entity root, const bool create, const std::size_t slot) {
    auto& em = m_editor.m_services->GetEntityManager();
    if (!m_editor.IsAuthoringCommandAllowed() || !em.IsAlive(root) ||
        !em.HasComponent<Scene::SceneRootComponent>(root)) return false;
    if (m_levelGraph && m_target == root && m_levelSlot == slot) return true;
    if (m_levelGraph && m_target == root && !ApplyLevelEdits()) return false;
    Asset::BlueprintAsset graph;
    if (!em.HasComponent<Scene::LevelBlueprintComponent>(root)) {
        if (!create || slot != 0) return false;
        graph.parentKind = Asset::kLevelBlueprintKind;
        Asset::BlueprintNode start;
        start.id = 1;
        start.type = "event_level_start";
        graph.nodes.push_back(std::move(start));
        em.AddComponent<Scene::LevelBlueprintComponent>(root,
            Scene::LevelBlueprintComponent{Asset::SerializeBlueprintAsset(graph), {}});
        m_editor.m_sceneDirty = true;
    } else {
        const auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(root);
        if (slot >= level.GraphCount()) return false;
        auto decoded = Asset::ParseBlueprintAsset(level.Graph(slot));
        if (!decoded || decoded->parentKind != Asset::kLevelBlueprintKind) {
            prism::Application::get().notify("This Level Blueprint could not be opened", prism::ToastLevel::Error);
            return false;
        }
        graph = std::move(*decoded);
    }
    Close();
    m_levelGraph = true;
    m_levelSlot = slot;
    m_target = root;
    if (m_graph) {
        m_graph->setWatermark("Level Blueprint", "Event Graph", prism::Icon::Blueprint);
        LoadIntoGraph(graph);
    } else {
        m_loadedDocument = std::move(graph);
    }
    return true;
}

bool EditorBlueprintPanel::ApplyLevelEdits() {
    auto& em = m_editor.m_services->GetEntityManager();
    if (!m_levelGraph || !m_graph || !m_editor.IsAuthoringCommandAllowed() ||
        m_target != m_editor.GetDocumentSceneRoot() || !em.IsAlive(m_target) ||
        !em.HasComponent<Scene::LevelBlueprintComponent>(m_target)) return false;
    auto& level = em.GetComponent<Scene::LevelBlueprintComponent>(m_target);
    auto graph = FromGraph();
    if (!Asset::IsBlueprintAssetValid(graph)) return false;
    auto payload = Asset::SerializeBlueprintAsset(graph);
    if (payload.empty() || payload.size() > Scene::kMaximumLevelBlueprintGraphBytes) return false;
    if (m_levelSlot >= level.GraphCount()) return false;
    if (level.Graph(m_levelSlot) != payload) {
        level.Graph(m_levelSlot) = std::move(payload);
        m_editor.m_sceneDirty = true;
    }
    return true;
}

int EditorBlueprintPanel::SpawnLevelReference(const prism::Vec2 world, const bool interaction) {
    auto& em = m_editor.m_services->GetEntityManager();
    if (!m_levelGraph || !m_graph || !m_editor.IsAuthoringCommandAllowed() ||
        !em.IsAlive(m_target) || m_target != m_editor.GetDocumentSceneRoot() ||
        !em.HasComponent<Scene::LevelBlueprintComponent>(m_target)) return -1;
    const Scene::Entity target = m_editor.GetSelectedEntity();
    if (m_editor.m_selectedEntities.size() != 1U || !Scene::CanReferenceLevelBlueprintObject(em, m_target, target)) {
        prism::Application::get().notify("Select one object in the level Outliner first", prism::ToastLevel::Info);
        return -1;
    }
    if (interaction && !em.HasComponent<Scene::InteractionArea3DComponent>(target)) {
        prism::Application::get().notify("Select an Interaction Area in the Outliner for On Interact", prism::ToastLevel::Info);
        return -1;
    }
    const auto* type = Asset::FindBlueprintNodeType(interaction ? Asset::kLevelInteractNode : Asset::kLevelReferenceNode);
    if (!type) return -1;
    auto& refs = em.GetComponent<Scene::LevelBlueprintComponent>(m_target).references;
    const auto existing = std::ranges::find_if(refs, [&](const auto& ref) { return ref.target == target; });
    std::string id;
    if (existing != refs.end()) {
        id = existing->id;
    } else {
        if (refs.size() >= Scene::kMaximumLevelBlueprintReferences) {
            prism::Application::get().notify("This level has reached its reference limit", prism::ToastLevel::Warning);
            return -1;
        }
        do { id = std::to_string(Asset::GenerateAssetGuid().value); }
        while (std::ranges::any_of(refs, [&](const auto& ref) { return ref.id == id; }));
        refs.push_back({id, target});
        m_editor.m_sceneDirty = true;
    }
    prism::BlueprintNode n = MakeNode(*type, Asset::BlueprintAsset{}, {});
    const std::string label = m_editor.GetEntityDisplayLabel(target);
    n.title = interaction ? "On Interact" : "Level Object";
    n.subtitle = label;
    n.hostBinding = id;
    prism::BlueprintNodeSpec nodeSpec;
    nodeSpec.make = [n] { return n; };
    return m_graph->spawnNode(nodeSpec, world);
}

void EditorBlueprintPanel::ShowPinStyleMenu(prism::Rect anchor) {
    if (m_graph) m_graph->showPinStyleMenu(anchor);
}

void EditorBlueprintPanel::AddLevelReferenceAtCenter() {
    if (!m_graph) return;
    if (SpawnLevelReference(m_graph->screenToWorld(m_graph->rect().center())) >= 0) m_graph->commit("Add Level Reference");
}

bool EditorBlueprintPanel::Open(const std::string& path, const Scene::Entity target) {
    if (path.empty()) {
        return false;
    }
    if (m_pendingOpen && m_pendingOpen->path == path && m_pendingOpen->target == target) {
        return true;
    }
    if (IsOpen() && m_path == path) {
        if (m_pendingOpen) {
            if (m_loadSession != 0U) {
                m_editor.GetLoadingManager().CancelSession(m_loadSession);
                m_loadSession = 0U;
            }
            m_pendingOpen.reset();
        }
        m_target = target;
        m_sideDirty = true;
        return true;
    }
    if (m_dirty && IsOpen() && m_path != path) {
        m_editor.m_contentStatusMessage = "Save the current Blueprint before switching documents.";
        return false;
    }

    if (m_loadSession != 0U) {
        m_editor.GetLoadingManager().CancelSession(m_loadSession);
        m_loadSession = 0U;
    }
    m_pendingOpen.reset();

    std::filesystem::path real = m_editor.m_services->GetFileSystem().ResolveRealPath(path);
    if (real.empty()) {
        real = path;
    }

    auto pending = std::make_shared<PendingOpen>();
    pending->path = path;
    pending->target = target;
    const EditorLoadSessionId session = m_editor.GetLoadingManager().CreateSession();
    if (session == 0U) {
        m_editor.m_contentStatusMessage = "The editor loading service is shutting down.";
        return false;
    }

    const std::weak_ptr<PendingOpen> weakPending = pending;
    const EditorLoadRequestId request = m_editor.GetLoadingManager().Submit(
        session,
        100,
        [pending, real, path](const EditorLoadCancellation& cancellation,
                              const EditorLoadProgressReporter& progress) {
            if (cancellation.IsCancellationRequested()) {
                return;
            }
            progress.Report(EditorLoadStage::Reading, 0.1F, "Reading Blueprint document");

            Asset::BlueprintAsset loaded;
            bool loadedOk = false;
            const auto header = Asset::ReadAeFileHeader(real);
            const bool widgetGraph = Asset::IsWidgetBlueprintPath(path) && header &&
                header->assetType == Asset::AssetKind::Prefab;
            if (widgetGraph) {
                if (std::optional<Asset::BlueprintAsset> graph = Asset::LoadWidgetBlueprintGraph(real)) {
                    loaded = std::move(*graph);
                    loadedOk = true;
                }
            } else {
                loadedOk = Asset::LoadBlueprintAsset(real, loaded);
            }
            if (cancellation.IsCancellationRequested()) {
                return;
            }

            {
                std::lock_guard lock(pending->mutex);
                pending->succeeded = loadedOk;
                pending->widgetGraph = widgetGraph;
                if (loadedOk) {
                    pending->blueprint = std::move(loaded);
                } else {
                    pending->error = widgetGraph
                        ? "The Widget Blueprint file is missing, invalid, or unsupported."
                        : "The Blueprint file is missing, invalid, or unsupported.";
                }
            }
            progress.Report(EditorLoadStage::Processing, 0.9F,
                            loadedOk ? "Preparing Blueprint graph" : "Blueprint document read failed");
        },
        [weakPending](const EditorLoadResult& result) {
            if (const std::shared_ptr<PendingOpen> state = weakPending.lock()) {
                {
                    std::lock_guard lock(state->mutex);
                    state->cancelled = result.cancelled;
                    if (!result.succeeded && !result.cancelled && state->error.empty()) {
                        state->error = result.error;
                    }
                }
                state->finished.store(true, std::memory_order_release);
            }
        });

    if (request == 0U) {
        m_editor.GetLoadingManager().CancelSession(session);
        m_editor.m_contentStatusMessage = "The editor loading service rejected the Blueprint request.";
        return false;
    }

    m_loadSession = session;
    m_pendingOpen = std::move(pending);
    m_editor.m_contentStatusMessage = "Loading " + std::filesystem::path(path).filename().string() + "...";
    return true;
}

bool EditorBlueprintPanel::CancelPendingOpen(const std::string& path) {
    if (!m_pendingOpen || m_pendingOpen->path != path) {
        return false;
    }
    if (m_loadSession != 0U) {
        m_editor.GetLoadingManager().CancelSession(m_loadSession);
        m_loadSession = 0U;
    }
    const std::string loadingMessage =
        "Loading " + std::filesystem::path(path).filename().string() + "...";
    if (m_editor.m_contentStatusMessage == loadingMessage) {
        m_editor.m_contentStatusMessage.clear();
    }
    m_pendingOpen.reset();
    return true;
}

void EditorBlueprintPanel::Close() {
    if (m_loadSession != 0U) {
        m_editor.GetLoadingManager().CancelSession(m_loadSession);
        m_loadSession = 0U;
    }
    m_pendingOpen.reset();
    m_loadedDocument.reset();
    m_path.clear();
    m_widgetGraph = false;
    m_levelGraph = false;
    m_levelSlot = 0;
    m_target = Scene::kInvalidEntity;
    m_dirty = false;
    if (m_graph) {
        m_loading = true;
        m_graph->clear();
        m_loading = false;
    }
    m_sideDirty = true;
}

std::optional<Asset::BlueprintAsset> EditorBlueprintPanel::UnsavedFor(const std::string& path) const {
    if (!IsOpen() || path != m_path) {
        return std::nullopt;
    }
    return FromGraph();
}

bool EditorBlueprintPanel::Save() {
    if (m_levelGraph) {
        const bool saved = ApplyLevelEdits() && m_editor.SaveScene();
        if (saved) m_dirty = false;
        prism::Application::get().notify(saved ? "Saved Level Blueprint with the level" : "Save the level first",
                                        saved ? prism::ToastLevel::Success : prism::ToastLevel::Warning);
        return saved;
    }
    if (!IsOpen()) {
        return false;
    }
    std::filesystem::path real = m_editor.m_services->GetFileSystem().ResolveRealPath(m_path);
    if (real.empty()) {
        real = m_path;
    }
    const bool saved = m_widgetGraph ? Asset::SaveWidgetBlueprintGraph(real, FromGraph())
                                                                : Asset::SaveBlueprintAsset(FromGraph(), real);
    if (!saved) {
        if (prism::Application::exists()) {
            prism::Application::get().notify("Could not save " + m_path, prism::ToastLevel::Error);
        }
        return false;
    }
    m_dirty = false;
    m_editor.RefreshProjectFileIndex();
    if (prism::Application::exists()) {
        prism::Application::get().notify("Saved " + std::filesystem::path(m_path).filename().string(), prism::ToastLevel::Success, 1500);
    }
    return true;
}

void EditorBlueprintPanel::Compile() {
    if (!IsOpen() || !m_graph) {
        return;
    }
    if (m_levelGraph) {
        prism::BlueprintCompileReport report;
        auto& em = m_editor.m_services->GetEntityManager();
        if (!ApplyLevelEdits()) return;
        Core::BlueprintObjectHost host(em, nullptr, m_target);
        const auto graph = FromGraph();
        const auto compiled = Asset::CompileBlueprintGraph(graph, "LevelBlueprint", Asset::kLevelBlueprintKind, host);
        for (const auto& [id, msg] : compiled.problems) {
            report.nodeIssues[static_cast<int>(id)] = msg;
            report.messages.push_back(msg);
            ++report.errors;
        }
        for (const auto& diagnostic : compiled.result.diagnostics) {
            report.nodeIssues[static_cast<int>(diagnostic.at.line)] = diagnostic.message;
            report.messages.push_back(diagnostic.message);
            ++report.errors;
        }
        bool missing = false;
        for (const auto& node : graph.nodes) {
            if (node.type != Asset::kLevelReferenceNode && node.type != Asset::kLevelInteractNode) continue;
            const auto target = Scene::ResolveLevelBlueprintReference(em, m_target, node.variable);
            const bool interaction = node.type == Asset::kLevelInteractNode;
            if (target == Scene::kInvalidEntity || (interaction && !em.HasComponent<Scene::InteractionArea3DComponent>(target))) {
                report.nodeIssues[static_cast<int>(node.id)] = interaction
                    ? "Missing Interaction Area. Select the area and add a new On Interact event."
                    : "Missing object reference. Select the object and add a new reference.";
                report.messages.push_back(report.nodeIssues[static_cast<int>(node.id)]);
                ++report.warnings;
                missing = true;
            }
        }
        prism::Application::get().notify(report.errors ? "Level Blueprint compile failed" :
            missing ? "Compiled with unresolved object references" : "Level Blueprint compiled",
            report.errors ? prism::ToastLevel::Error : missing ? prism::ToastLevel::Warning : prism::ToastLevel::Success);
        m_graph->setCompileResult(std::move(report));
        return;
    }
    static_cast<void>(m_editor.CompileEntityEditor());
    prism::BlueprintCompileReport report;
    if (m_editor.m_entityEditSession.has_value()) {
        for (const Editor::EntityCompileProblem& problem : m_editor.m_entityEditSession->problems) {
            if (problem.scriptPath != m_path) {
                continue;
            }
            ++report.errors;
            report.messages.push_back(problem.message);
            if (problem.blueprintNode != 0U) {
                report.nodeIssues[static_cast<int>(problem.blueprintNode)] = problem.message;
            }
        }
    }
    // Button action names are local to this project. Renamed/deleted actions shouldn't silently pass Compile.
    const auto actions = InputEventChoices("input_on_action_pressed");
    for (const prism::BlueprintNode& node : m_graph->nodes()) {
        const auto* event = Asset::FindBlueprintInputNode(NodeKey(node));
        if (!event || event->keyboard || node.inputs.empty() || !m_graph->isPinConnected(node.id, 0, false)) continue;
        const std::string& name = node.inputs.front().defaultValue;
        if (std::find(actions.begin(), actions.end(), name) != actions.end() || report.nodeIssues.contains(node.id)) continue;
        const std::string message = node.title + ": select a Button action from Project Input Settings";
        ++report.errors;
        report.messages.push_back(message);
        report.nodeIssues[node.id] = message;
    }
    // A widget node names a widget the widget has.
    if (widgetsProvider) {
        std::vector<std::string> all;
        for (const auto& entry : widgetsProvider()) {
            all.push_back(entry.first);
        }
        for (const prism::BlueprintNode& node : m_graph->nodes()) {
            const std::string key = NodeKey(node);
            const int pin = WidgetPinOf(node);
            if (!IsWidgetNode(key) || pin < 0 || m_graph->isPinConnected(node.id, pin, true)) {
                continue;
            }
            const std::string& name = node.inputs[static_cast<std::size_t>(pin)].defaultValue;
            const bool anyAllowed = key == "ui_on_clicked" || key == "ui_on_changed" || key == "ui_on_committed";
            if ((name.empty() && anyAllowed) || std::find(all.begin(), all.end(), name) != all.end()) {
                continue;
            }
            const std::string message = node.title + ": the widget has no " + (name.empty() ? std::string("widget named here") : "widget named \"" + name + "\"");
            ++report.errors;
            report.messages.push_back(message);
            report.nodeIssues[node.id] = message;
        }
    }
    m_graph->setCompileResult(std::move(report));
}

void EditorBlueprintPanel::SelectNode(const std::uint32_t node) {
    if (!m_graph || m_graph->findNode(static_cast<int>(node)) == nullptr) {
        return;
    }
    m_graph->clearSelection();
    m_graph->select(static_cast<int>(node));
    m_graph->frameSelection();
}

void EditorBlueprintPanel::Refresh() {
    if (m_levelGraph && (m_target != m_editor.GetDocumentSceneRoot() ||
        !m_editor.m_services->GetEntityManager().IsAlive(m_target))) {
        Close();
        return;
    }
    // The scheduler publishes completion callbacks on the editor thread. Consume the owned
    // document here so graph/UI mutation never occurs on a worker.
    if (m_pendingOpen && m_pendingOpen->finished.load(std::memory_order_acquire)) {
        const std::shared_ptr<PendingOpen> completed = m_pendingOpen;
        Asset::BlueprintAsset loaded;
        bool succeeded = false;
        bool widgetGraph = false;
        bool cancelled = false;
        std::string error;
        {
            std::lock_guard lock(completed->mutex);
            loaded = std::move(completed->blueprint);
            succeeded = completed->succeeded;
            widgetGraph = completed->widgetGraph;
            cancelled = completed->cancelled;
            error = completed->error;
        }
        m_pendingOpen.reset();
        m_loadSession = 0U;

        if (succeeded) {
            if (m_dirty && IsOpen() && m_path != completed->path) {
                m_editor.m_contentStatusMessage =
                    "The Blueprint finished loading, but the current document has unsaved changes. Save it before switching.";
            } else {
                m_path = completed->path;
                m_widgetGraph = widgetGraph;
                m_target = completed->target;
                if (m_graph) {
                    if (m_widgetGraph) {
                        m_graph->setWatermark("Widget Blueprint", "UI graph", prism::Icon::BlueprintClass);
                    } else {
                        m_graph->setWatermark("Blueprint Class", "Event Graph", prism::Icon::BlueprintClass);
                    }
                    LoadIntoGraph(loaded);
                } else {
                    m_loadedDocument = std::move(loaded);
                    m_dirty = false;
                    m_sideDirty = true;
                }
                m_editor.m_contentStatusMessage.clear();
            }
        } else if (!cancelled) {
            m_editor.m_contentStatusMessage = error.empty()
                ? "Could not open " + completed->path + " as a Blueprint."
                : "Could not open " + completed->path + ": " + error;
        }
    }

    if (IsOpen()) {
        const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
        if (!em.IsAlive(m_target)) {
            // The scene was rebuilt (Simulate stopped, Revert): the object whose Script slot names
            // this Blueprint is the same object under a new handle - the graph stays open on it.
            m_target = FindUser(m_path);
            m_sideDirty = true;   // Details shows the object under its new handle
            if (m_target == Scene::kInvalidEntity) {
                if (Dirty()) {
                    static_cast<void>(Save());   // its edits are kept even when its object is gone
                }
                Close();
            }
        }
        // Its object came back (the Entity Editor reopened with the same handle): Details names it again.
        if (em.IsAlive(m_target) != m_shownTargetAlive) {
            m_sideDirty = true;
        }
    }
    if (!m_graph) {
        return;
    }
    // The variables changed (here or in PRISM's Variables window): Details and the palette follow.
    const auto& now = m_graph->variables();
    bool same = now.size() == m_shownVariables.size() && m_exposed == m_shownExposed;
    for (std::size_t i = 0U; same && i < now.size(); ++i) {
        same = now[i].name == m_shownVariables[i].name && now[i].type == m_shownVariables[i].type && now[i].value == m_shownVariables[i].value;
    }
    if (!same || m_sideDirty) {
        m_shownVariables = now;
        m_shownExposed = m_exposed;
        m_graph->setNodeLibrary(Library());
        RebuildSide();
    }
}

std::vector<std::string> EditorBlueprintPanel::InputEventChoices(const std::string_view key) const {
    const auto* event = Asset::FindBlueprintInputNode(key);
    if (!event) return {};
    std::vector<std::string> values;
    if (event->keyboard) {
        for (int i = 1; i < static_cast<int>(Input::KeyCode::Count); ++i) {
            const auto name = Input::GetKeyName(static_cast<Input::KeyCode>(i));
            if (!name.empty()) values.emplace_back(name);
        }
    } else {
        const auto& project = m_editor.m_services->GetInputMap().GetActions();
        for (const auto& action : project) {
            if (action.type == Input::InputActionType::Button) values.push_back(action.name);
        }
        for (const auto& action : Gameplay::MakeDefaultGameplayActions()) {
            if (action.type == Input::InputActionType::Button &&
                std::none_of(project.begin(), project.end(), [&](const auto& configured) { return configured.name == action.name; }) &&
                m_editor.m_services->GetInputSystem().HasAction(action.name)) {
                values.push_back(action.name);
            }
        }
    }
    return values;
}

std::vector<std::string> EditorBlueprintPanel::SavedLevelChoices() const {
    // The cached index has checked the envelope header and excludes symlinks.
    // Use the same project-relative path that the runtime and packager read.
    const auto& projectFile = m_editor.GetProjectFilePath();
    if (projectFile.empty()) return {};
    const auto snapshot = m_editor.m_services->GetProjectFileIndex().GetSnapshot();
    if (snapshot.contentRoot.empty()) return {};
    std::error_code error;
    const auto projectRoot = std::filesystem::absolute(projectFile, error).lexically_normal().parent_path();
    if (error) return {};
    const auto content = std::filesystem::absolute(snapshot.contentRoot, error).lexically_normal();
    if (error) return {};
    const auto contentRelative = content.lexically_relative(projectRoot);
    if (contentRelative.empty() || *contentRelative.begin() == "..") return {};
    std::vector<std::string> choices;
    for (const auto& entry : snapshot.entries) {
        if (!entry.sceneLevel) continue;
        const auto path = (contentRelative / entry.relativePath).lexically_normal().generic_u8string();
        choices.emplace_back(path.begin(), path.end());
    }
    return choices;
}

void EditorBlueprintPanel::AddNodeDetails(prism::PropertyGrid& grid, const prism::BlueprintNode& node) {
    const std::string key = NodeKey(node);
    const Asset::BlueprintNodeType* const type = key.empty() ? nullptr : Asset::FindBlueprintNodeType(key);
    const int cat = grid.addCategory("Node: " + node.title);
    if (type != nullptr) {
        auto category = prism::make<prism::Label>(type->category);
        category->setColor(prism::ThemeColor(&prism::Theme::textDim));
        grid.addRow(cat, "Category", category);
        if (!type->tooltip.empty()) {
            auto about = prism::make<prism::Label>(type->tooltip, prism::FontRole::Small);
            about->setColor(prism::ThemeColor(&prism::Theme::textDim));
            grid.addRow(cat, "Does", about, type->tooltip);
        }
    }
    const int nodeId = node.id;
    const int widgetPin = WidgetPinOf(node);
    for (int i = 0; i < static_cast<int>(node.inputs.size()); ++i) {
        const prism::BlueprintPin& pin = node.inputs[static_cast<std::size_t>(i)];
        if (pin.type == PT::Exec) {
            continue;
        }
        if (pin.type == PT::Array && !m_graph->isPinConnected(nodeId, i, true)) {
            // Nothing to type: an array comes from a wire (empty when there is none).
            auto empty = prism::make<prism::Label>("(wire an array)");
            empty->setColor(prism::ThemeColor(&prism::Theme::textDim));
            grid.addRow(cat, pin.name, empty, "Wire an array here, from a variable or a node");
            continue;
        }
        if (m_graph->isPinConnected(nodeId, i, true)) {
            auto wired = prism::make<prism::Label>("(wired)");
            wired->setColor(prism::ThemeColor(&prism::Theme::textDim));
            grid.addRow(cat, pin.name, wired, "Takes its value from the wire");
            continue;
        }
        const auto set = [this, nodeId, i](const std::string& value) {
            if (m_graph && m_graph->setPinDefault(nodeId, i, value)) {
                m_dirty = true;
                m_sideDirty = true;
            } else if (prism::Application::exists()) {
                prism::Application::get().notify("'" + value + "' is not a value this input takes", prism::ToastLevel::Warning, 1800);
            }
        };
        prism::Ref<prism::Widget> editor;
        const bool levelPicker = key == "open_level" && pin.name == "Level";
        std::vector<std::string> choices = levelPicker ? SavedLevelChoices()
            : (i == widgetPin ? WidgetChoices(key) : std::vector<std::string>{});
        if (choices.empty() && i == widgetPin) {
            choices = InputEventChoices(key);
            if (choices.empty()) choices = FixedChoicesFor(key);
        }
        if (!choices.empty()) {
            std::vector<std::string> items = choices;
            int current = -1;
            for (std::size_t c = 0U; c < items.size(); ++c) {
                current = items[c] == pin.defaultValue ? static_cast<int>(c) : current;
            }
            if (current < 0) {
                items.insert(items.begin(), pin.defaultValue.empty()
                    ? std::string(levelPicker ? "Choose saved level..." : "(any)")
                    : pin.defaultValue + (levelPicker ? "  (not in list)" : "  (missing)"));
                current = 0;
            }
            const bool extra = items.size() > choices.size();
            auto combo = prism::make<prism::ComboBox>(items, current);
            combo->onChange = [set, choices, extra](const int v) {
                const int at = v - (extra ? 1 : 0);
                if (at >= 0 && static_cast<std::size_t>(at) < choices.size()) {
                    set(choices[static_cast<std::size_t>(at)]);
                }
            };
            editor = combo;
        } else if (pin.type == PT::Bool) {
            auto check = prism::make<prism::CheckBox>("", pin.defaultValue == "true");
            check->onChange = [set](const bool on) { set(on ? "true" : "false"); };
            editor = check;
        } else if (pin.type == PT::Float || pin.type == PT::Int) {
            float value = 0.0F;
            try {
                value = pin.defaultValue.empty() ? 0.0F : std::stof(pin.defaultValue);
            } catch (...) {
            }
            const bool integer = pin.type == PT::Int;
            auto number = prism::make<prism::NumberField>(value, integer ? 1.0F : 0.05F, integer ? 0 : 3);
            number->onCommit = [set, integer](const float v) {
                char text[48];
                if (integer) {
                    std::snprintf(text, sizeof(text), "%ld", std::lround(v));
                } else {
                    std::snprintf(text, sizeof(text), "%g", static_cast<double>(v));
                }
                set(text);
            };
            editor = number;
        } else {
            auto field = prism::make<prism::TextInput>(pin.defaultValue,
                levelPicker ? "No saved levels in project" : (pin.type == PT::Color ? "r,g,b (0..1)" : ""));
            field->onCommit = [set](const std::string& v) { set(v); };
            editor = field;
        }
        // Back to what the node starts with.
        std::string initial;
        if (type != nullptr) {
            const prism::BlueprintNode fresh = MakeNode(*type, Asset::BlueprintAsset{}, {});
            if (static_cast<std::size_t>(i) < fresh.inputs.size()) {
                initial = fresh.inputs[static_cast<std::size_t>(i)].defaultValue;
            }
        }
        auto reset = prism::make<prism::Button>("", prism::Icon::Undo, prism::ButtonStyle::Flat);
        reset->setTooltip("Reset to its default (" + (initial.empty() ? std::string("empty") : initial) + ")");
        reset->setEnabled(pin.defaultValue != initial);
        reset->onClick = [set, initial] { set(initial); };
        auto row = prism::hbox(4.0F);
        row->add(editor, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
        row->add(reset, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
        grid.addRow(cat, pin.name, row, std::string(TypeName(pin.type)) + " input");
    }
}

void EditorBlueprintPanel::RebuildSide() {
    m_sideDirty = false;
    if (!m_side) {
        return;
    }
    auto grid = prism::make<prism::PropertyGrid>();
    // The node picked in the graph, as the standard Details: what it is and every input it takes.
    if (m_graph && m_graph->selectedCount() == 1) {
        if (const prism::BlueprintNode* node = m_graph->findNode(m_graph->selectedIds().front())) {
            AddNodeDetails(*grid, *node);
        }
    }
    const int classCat = grid->addCategory(m_levelGraph ? "Level Blueprint" : "Class");
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    const std::string target = IsOpen() && em.IsAlive(m_target) ? m_editor.GetEntityDisplayLabel(m_target) : std::string("None");
    m_shownTargetAlive = IsOpen() && em.IsAlive(m_target);
    grid->addRow(classCat, "Target", prism::make<prism::Label>(target + "  (" + ParentKind() + ")"), "The object this Blueprint drives");
    auto file = prism::make<prism::Label>(m_levelGraph ? "Stored in this level" : IsOpen() ? m_path : std::string("None"));
    file->setColor(prism::ThemeColor(&prism::Theme::textDim));
    grid->addRow(classCat, "File", file, m_path);

    const int varsCat = grid->addCategory("Variables");
    if (m_graph) {
        for (const prism::BlueprintVariable& variable : m_graph->variables()) {
            const std::string name = variable.name;
            auto row = prism::hbox(4.0F);
            auto field = prism::make<prism::TextInput>(name, "Name");
            field->onCommit = [this, name](const std::string& to) {
                if (m_graph && m_graph->renameVariable(name, to)) {
                    if (const auto array = m_arrayTypes.find(name); array != m_arrayTypes.end()) {
                        const T type = array->second;
                        m_arrayTypes.erase(array);
                        m_arrayTypes[to] = type;
                    }
                    if (m_exposed.erase(name) > 0U) {
                        m_exposed.insert(to);
                    }
                    m_dirty = true;
                    m_sideDirty = true;
                }
            };
            auto value = prism::make<prism::TextInput>(variable.value, "Default");
            value->setTooltip("Its starting value (\"6.0\", \"true\", \"0,1,0\", text)");
            value->onCommit = [this, name](const std::string& to) {
                if (m_graph && m_graph->setVariableValue(name, to)) {
                    m_dirty = true;
                }
            };
            auto exposed = prism::make<prism::CheckBox>("", m_exposed.contains(name));
            exposed->setTooltip("Instance Editable: each object using this Blueprint sets its own value in Inspector");
            exposed->onChange = [this, name](const bool on) {
                if (on) {
                    m_exposed.insert(name);
                } else {
                    m_exposed.erase(name);
                }
                m_dirty = true;
            };
            auto remove = prism::make<prism::Button>("", prism::Icon::Trash, prism::ButtonStyle::Flat);
            remove->setTooltip("Remove the variable and its Get / Set nodes");
            remove->onClick = [this, name] {
                if (m_graph && m_graph->removeVariable(name)) {
                    m_exposed.erase(name);
                    m_dirty = true;
                    m_sideDirty = true;
                }
            };
            row->add(field, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
            row->add(value, prism::Slot{1.0F, {}, prism::HAlign::Fill, prism::VAlign::Center});
            if (!m_levelGraph) row->add(exposed, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
            row->add(remove, prism::Slot{0.0F, {}, prism::HAlign::Left, prism::VAlign::Center});
            grid->addRow(varsCat, TypeName(variable.type), row);
        }
    }
    auto add = prism::make<prism::Button>("Add", prism::Icon::Plus, prism::ButtonStyle::Default);
    add->setEnabled(IsOpen());
    std::weak_ptr<prism::Button> weakAdd = add;
    add->onClick = [this, weakAdd] {
        const auto addOf = [this](const PT type) {
            return [this, type] {
                if (m_graph != nullptr && m_graph->addVariable("NewVar", type, {}) != nullptr) {
                    m_dirty = true;
                    m_sideDirty = true;
                }
            };
        };
        const auto addArray = [this](const T type) {
            return [this, type] {
                if (m_graph == nullptr) {
                    return;
                }
                if (const auto* variable = m_graph->addVariable("NewArray", PT::Array, {})) {
                    m_arrayTypes[variable->name] = type;
                    m_dirty = true;
                    m_sideDirty = true;
                }
            };
        };
        std::vector<prism::MenuItem> items{
            prism::MenuItem::Item("Float", addOf(PT::Float), "", prism::Icon::ParamFloat),
            prism::MenuItem::Item("Int", addOf(PT::Int), "", prism::Icon::ParamFloat),
            prism::MenuItem::Item("Bool", addOf(PT::Bool), "", prism::Icon::ParamBool),
            prism::MenuItem::Item("Vector", addOf(PT::Vector), "", prism::Icon::ParamVector),
            prism::MenuItem::Item("String", addOf(PT::String), "", prism::Icon::Script),
            prism::MenuItem::Item("Object", addOf(PT::Object), "", prism::Icon::Object3D),
            prism::MenuItem::Sep(),
            prism::MenuItem::Item("Object Array", addArray(T::ObjectArray), "", prism::Icon::Object3D),
            prism::MenuItem::Item("Int Array", addArray(T::IntArray), "", prism::Icon::ParamFloat),
            prism::MenuItem::Item("Float Array", addArray(T::FloatArray), "", prism::Icon::ParamFloat),
            prism::MenuItem::Item("String Array", addArray(T::StringArray), "", prism::Icon::Script),
        };
        if (m_levelGraph) {
            // Keep per-Play state small; external object references use authored Level Object nodes.
            std::erase_if(items, [](const prism::MenuItem& item) {
                return item.separator || item.label == "Object" || item.label.ends_with(" Array");
            });
        }
        if (auto b = weakAdd.lock()) {
            prism::showMenu(std::move(items), b->rect(), prism::PopupPlacement::Below);
        }
    };
    grid->addRow(varsCat, "", add);
    m_side->setContent(prism::make<FitWidth>(grid));
}

Scene::Entity EditorBlueprintPanel::FindUser(const std::string& path) const {
    if (path.empty()) {
        return Scene::kInvalidEntity;
    }
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    for (const Scene::Entity object : m_editor.CollectEntityEditorObjects()) {
        if (em.IsAlive(object) && em.HasComponent<Scene::ScriptComponent>(object) &&
            em.GetComponent<Scene::ScriptComponent>(object).scriptAssetPath == path) {
            return object;
        }
    }
    return Scene::kInvalidEntity;
}

namespace {

/// A character's starting controls, on Event Tick (node 2): WASD moves it along its own forward
/// and right (the Input Map's MoveForward and MoveHorizontal), Jump jumps. Ordinary nodes, so
/// they can be changed like any others.
void AddCharacterControls(Asset::BlueprintAsset& blueprint) {
    const auto node = [&blueprint](const std::uint32_t id, const char* type, const float x, const float y,
                                   std::vector<std::string> values = {}) {
        Asset::BlueprintNode n;
        n.id = id;
        n.type = type;
        n.x = x;
        n.y = y;
        n.inputValues = std::move(values);
        blueprint.nodes.push_back(std::move(n));
    };
    const auto wire = [&blueprint](const std::uint32_t from, const std::uint32_t fromPin, const std::uint32_t to, const std::uint32_t toPin) {
        blueprint.wires.push_back(Asset::BlueprintWire{from, fromPin, to, toPin});
    };
    // Forward and back.
    node(3U, "add_movement_input", 420.0F, 200.0F);
    node(4U, "vector_scale", 160.0F, 330.0F);
    node(5U, "get_forward_vector", -120.0F, 330.0F);
    node(6U, "input_axis_value", -120.0F, 420.0F, {"MoveForward"});
    // Left and right.
    node(7U, "add_movement_input", 760.0F, 200.0F);
    node(8U, "vector_scale", 500.0F, 470.0F);
    node(9U, "get_right_vector", 220.0F, 470.0F);
    node(10U, "input_axis_value", 220.0F, 560.0F, {"MoveHorizontal"});
    // Jump.
    node(11U, "branch", 1100.0F, 200.0F);
    node(12U, "input_pressed", 820.0F, 330.0F, {"Jump"});
    node(13U, "character_jump", 1360.0F, 200.0F);
    wire(2U, 0U, 3U, 0U);
    wire(5U, 0U, 4U, 0U);
    wire(6U, 0U, 4U, 1U);
    wire(4U, 0U, 3U, 1U);
    wire(3U, 0U, 7U, 0U);
    wire(9U, 0U, 8U, 0U);
    wire(10U, 0U, 8U, 1U);
    wire(8U, 0U, 7U, 1U);
    wire(7U, 0U, 11U, 0U);
    wire(12U, 0U, 11U, 1U);
    wire(11U, 0U, 13U, 0U);
}

} // namespace

std::string EditorBlueprintPanel::CreateFor(const Scene::Entity target, const std::filesystem::path& absolutePath) {
    const Scene::IEntityManager& em = m_editor.m_services->GetEntityManager();
    if (!em.IsAlive(target)) {
        return {};
    }
    m_target = target;
    // The standard starting graph: Event Ready (BeginPlay) and Event Tick.
    Asset::BlueprintAsset blueprint;
    blueprint.parentKind = ParentKind();
    Asset::BlueprintNode ready;
    ready.id = 1U;
    ready.type = "event_ready";
    ready.x = 0.0F;
    ready.y = 0.0F;
    Asset::BlueprintNode tick;
    tick.id = 2U;
    tick.type = "event_tick";
    tick.x = 0.0F;
    tick.y = 200.0F;
    blueprint.nodes = {ready, tick};
    // A player is already moved by the engine's own input (and looks, jumps, interacts); only a character that is not
    // the player is given controls, or a Player3D with the starter graph would walk twice as fast.
    if (em.HasComponent<Scene::CharacterControllerComponent>(target) && !em.HasComponent<Scene::PlayerComponent>(target)) {
        AddCharacterControls(blueprint);
    }
    std::error_code error;
    std::filesystem::create_directories(absolutePath.parent_path(), error);
    if (!Asset::SaveBlueprintAsset(blueprint, absolutePath)) {
        return {};
    }
    const std::string path = ProjectPath(absolutePath);
    // The target's Script is the Blueprint (one undo step), added when it has none.
    m_editor.SelectEntity(target);
    Scene::ScriptComponent script;
    if (em.HasComponent<Scene::ScriptComponent>(target)) {
        script = em.GetComponent<Scene::ScriptComponent>(target);
    }
    const bool already = em.HasComponent<Scene::ScriptComponent>(target) && script.scriptAssetPath == path;
    script.scriptAssetPath = path;
    script.exportValues.clear();
    if (!already && !m_editor.SetSelectedSceneComponent(EditorSceneComponentKind::Script, script)) {
        // Not attached: no Blueprint left lying about that nothing uses.
        std::filesystem::remove(absolutePath, error);
        return {};
    }
    m_editor.RefreshProjectFileIndex();
    return path;
}

} // namespace AE::Editor
