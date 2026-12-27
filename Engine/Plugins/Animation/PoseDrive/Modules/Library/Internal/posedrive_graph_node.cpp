// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "posedrive_graph_node.h"
#include "posedrive_library_clips.h"
#include "posedrive_live_trace.h"

#include "ae_plugin.hpp"
#include "posedrive_clip_names.h"
#include "posedrive_pose_search_fields.h"
#include "posedrive_pose_search_node.h"
#include "posedrive_role_player.h"
#include "posedrive_runtime_databases.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace AE::PoseDrive {

namespace {

/// The node's settings as the runtime reads them.
/// Why the node's `environment.profile` cannot be used (empty: it can, or there is none).
std::string ProfileProblem(const ae::GraphNode& node) {
    std::string id;
    if (!node.Text("environment.profile", id) || id.empty() || LoadedEnvironments()->Find(id) != nullptr) {
        return {};
    }
    return "the environment profile \"" + id + "\" is not in the project";
}

std::vector<NodeSetting> ReadSettings(const ae::GraphNode& node) {
    std::vector<NodeSetting> settings;
    for (std::uint32_t i = 0U; i < node.SettingCount(); ++i) {
        std::int32_t kind = AE_GRAPH_SETTING_FLOAT;
        NodeSetting setting;
        setting.name = node.SettingName(i, &kind);
        if (kind == AE_GRAPH_SETTING_TEXT) {
            setting.kind = SettingKind::Text;
            static_cast<void>(node.Text(setting.name.c_str(), setting.text));
        } else {
            setting.kind = kind == AE_GRAPH_SETTING_BOOL ? SettingKind::Bool : SettingKind::Float;
            setting.value = static_cast<float>(node.NumberOr(setting.name.c_str(), 0.0));
        }
        settings.push_back(std::move(setting));
    }
    // An environment profile gives every probe and shape distance; the node's own settings after it win.
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        if (it->name != "environment.profile") {
            continue;
        }
        const std::shared_ptr<const EnvironmentProfile> profile = LoadedEnvironments()->Find(it->text);
        settings.erase(it);
        if (profile != nullptr) {
            std::vector<NodeSetting> base = NodeSettingsOfProfile(*profile);
            settings.insert(settings.begin(), std::make_move_iterator(base.begin()), std::make_move_iterator(base.end()));
        }
        break;
    }
    return settings;
}

class Instance final : public ae::GraphNodeInstance {
public:
    explicit Instance(std::unique_ptr<PoseSearchNode> node) : m_node(std::move(node)) {}

    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Clone() const override {
        return std::make_unique<Instance>(m_node->Clone());
    }
    [[nodiscard]] bool Step(const ae::GraphContext& context, const AeGraphStep& step, AeGraphPlayback& out) override {
        StepInput input;
        input.deltaSeconds = step.deltaSeconds;
        input.playing = step.playing != 0;
        input.playingClip = step.playingClip;
        input.playingTimeSeconds = step.playingTimeSeconds;
        input.preview = step.structSize >= offsetof(AeGraphStep, isLive) + sizeof(step.isLive) && step.isLive == 0;
        if (ae::Plugin::Graph()->header.version >= AE_GRAPH_PLAYBACK_STATUS_VERSION &&
            step.structSize >= offsetof(AeGraphStep, playbackStatus) + sizeof(step.playbackStatus) &&
            step.playbackStatus && step.playbackStatus->structSize >= sizeof(AeGraphPlaybackStatus)) {
            const auto& status = *step.playbackStatus;
            input.hasPlaybackStatus = true;
            input.pendingClip = status.pendingClip;
            input.unavailableClip = status.unavailableClip;
            input.playingDurationSeconds = status.durationSeconds;
            input.playingAtEnd = status.atEnd != 0U;
        }
        input.supportsRateOnly = step.structSize >= offsetof(AeGraphStep, playbackCapabilities) + sizeof(step.playbackCapabilities) &&
            (step.playbackCapabilities & AE_GRAPH_PLAYBACK_RATE_ONLY) != 0U &&
            out.structSize >= offsetof(AeGraphPlayback, flags) + sizeof(out.flags);
        input.supportsPoseSettle = input.supportsRateOnly &&
            ae::Plugin::Graph()->header.version >= AE_GRAPH_POSE_SETTLE_VERSION;
        if (ae::Plugin::Graph()->header.version >= AE_GRAPH_CONTROLLER_MOTION_VERSION &&
            step.structSize >= offsetof(AeGraphStep, controllerMotion) + sizeof(step.controllerMotion) &&
            step.controllerMotion && step.controllerMotion->structSize >= sizeof(AeGraphControllerMotion)) {
            const auto& m = *step.controllerMotion;
            const auto v = [](const float* xyz) { return Math::Vector3{xyz[0],xyz[1],xyz[2]}; };
            input.controllerMotion = ControllerMotion{m.source,m.sequence,m.seconds,m.remainingStopMetres,
                m.grounded != 0,m.braking != 0,m.blocked != 0,v(m.actual),v(m.desired),v(m.travel),
                v(m.position),v(m.right),v(m.forward)};
        }
        input.vectorParameter = [&context](const std::string& name, Math::Vector3& value) {
            float xyz[3]{};
            if (!context.Vector(name.c_str(), xyz)) {
                return false;
            }
            value = Math::Vector3{xyz[0], xyz[1], xyz[2]};
            return true;
        };
        input.numberParameter = [&context](const std::string& name, double& value) {
            return context.Number(name.c_str(), value);
        };
        if (ae::Plugin::Physics() != nullptr) {
            input.raycast = [](const Math::Vector3& origin, const Math::Vector3& direction, const float range,
                               const std::uint32_t layerMask, ProbeHit& hit) {
                const float from[3] = {origin.x, origin.y, origin.z};
                const float along[3] = {direction.x, direction.y, direction.z};
                const std::optional<ae::PhysicsHit> found = ae::Raycast(from, along, range, layerMask);
                if (!found) {
                    return false;
                }
                hit.distance = found->distance;
                hit.point = Math::Vector3{found->point[0], found->point[1], found->point[2]};
                hit.normal = Math::Vector3{found->normal[0], found->normal[1], found->normal[2]};
                return true;
            };
        }
        if (ae::Plugin::Graph()->header.version >= AE_GRAPH_TRAJECTORY_TRACE_VERSION &&
            step.structSize >= offsetof(AeGraphStep,publishTrajectory)+sizeof(step.publishTrajectory) &&
            step.publishTrajectory) {
            input.publishTrajectory=[&](const auto& samples,const auto& past,std::uint32_t count,const auto& stages) {
                AeGraphTrajectoryTrace trace{};
                for (std::size_t i=0;i<samples.size();++i) {
                    std::copy(samples[i].begin(),samples[i].end(),trace.query[i]);
                    trace.stageRows[i]=stages[i];
                }
                trace.pastCount=count;
                for (std::size_t i=0;i<count;++i) {
                    trace.past[i][0]=past[i].x;
                    trace.past[i][1]=past[i].y;
                    trace.past[i][2]=past[i].z;
                }
                step.publishTrajectory(step.trajectoryContext,&trace);
            };
        }
        const auto owner = ae::GraphLiveOwner(step);
        const PoseSearchReason reason = m_node->LastDecision().reason;
        // The editor first populates the SDK project index after plugins load. Recover on entering Play
        // or on a missing runtime database/router, without touching the steady-state search path.
        if (owner && (reason == PoseSearchReason::None || reason == PoseSearchReason::NoDatabase)) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= m_nextProjectLookup) {
                m_nextProjectLookup = now + std::chrono::seconds(1);
                RefreshProjectDatabasesIfStale();
            }
        }
        m_liveTrace.BeforeStep(owner, *m_node);
        const std::optional<Playback> change = m_node->Step(input);
        m_liveTrace.AfterStep(*m_node);
        if (!change) {
            return false;
        }
        if (change->rateOnly && !input.supportsRateOnly) return false;
        if (input.supportsRateOnly) out.flags = change->rateOnly ? AE_GRAPH_PLAYBACK_RATE_ONLY : 0U;
        if (input.supportsPoseSettle && change->poseSettle) {
            out.flags |= AE_GRAPH_PLAYBACK_POSE_SETTLE;
            if (change->plantedSettle) out.flags |= AE_GRAPH_PLAYBACK_PLANTED_SETTLE;
            if (ae::Plugin::Graph()->header.version >= AE_GRAPH_SETTLE_FACING_VERSION)
                out.flags |= AE_GRAPH_PLAYBACK_KEEP_SETTLE_FACING;
        }
        out.clip = change->clip;
        out.timeSeconds = change->timeSeconds;
        out.speed = change->speed;
        out.loop = change->loop ? 1 : 0;
        out.fadeSeconds = change->fadeSeconds;
        return true;
    }
    [[nodiscard]] std::string Explain() const override {
        return m_node->Explain();
    }

private:
    std::unique_ptr<PoseSearchNode> m_node;
    LivePoseTraceBinding m_liveTrace;
    std::chrono::steady_clock::time_point m_nextProjectLookup{};
};

/// A node names its database by id; the project's built databases are loaded on the first node that asks.
void EnsureDatabase(const ae::GraphNode& node) {
    std::string id;
    if (node.Text("database", id) && !id.empty()) {
        static_cast<void>(LoadProjectDatabaseIfMissing(id));
    }
    // A node with traversal rules needs the rule set.
    if (std::string rules; node.Text("traversal.rules", rules) && !rules.empty() && LoadedTraversals()->Find(rules) == nullptr) {
        static_cast<void>(LoadProjectDatabases());
    }
    // A node with an environment profile needs it.
    if (std::string profile; node.Text("environment.profile", profile) && !profile.empty() && LoadedEnvironments()->Find(profile) == nullptr) {
        static_cast<void>(LoadProjectDatabases());
    }
    // A node that follows a router needs the router, and then every database it can give.
    if (node.Text("router", id) && !id.empty()) {
        if (LoadedRouters()->Find(id) == nullptr) {
            static_cast<void>(LoadProjectDatabases());
        }
        std::vector<std::string> pending{id};
        std::set<std::string> seen;
        while (!pending.empty()) {
            const std::string current = std::move(pending.back());
            pending.pop_back();
            if (!seen.insert(current).second) {
                continue;
            }
            const std::shared_ptr<const Router> router = LoadedRouters()->Find(current);
            if (router == nullptr) {
                continue;
            }
            for (const RouterRoute& route : router->routes) {
                if (!route.database.empty()) {
                    static_cast<void>(LoadProjectDatabaseIfMissing(route.database));
                } else {
                    pending.push_back(route.router);
                }
            }
        }
    }
}

ae::GraphField ChoiceField(std::string name, std::string label, std::string tooltip, std::vector<std::string> choices) {
    ae::GraphField field;
    field.kind = ae::GraphField::Kind::Choice;
    field.name = std::move(name);
    field.label = std::move(label);
    field.tooltip = std::move(tooltip);
    field.choices = std::move(choices);
    return field;
}

ae::GraphField DatabaseField(std::string name, std::string label, std::string tooltip) {
    RefreshProjectDatabasesIfStale();
    auto field = ChoiceField(std::move(name), std::move(label), std::move(tooltip), LoadedDatabases()->Ids());
    field.choiceLabels = ProjectDatabaseLabels(field.choices);
    return field;
}

ae::GraphField NumberField(std::string name, std::string label, std::string tooltip, const double minimum, const double maximum, const double value) {
    ae::GraphField field;
    field.kind = ae::GraphField::Kind::Number;
    field.name = std::move(name);
    field.label = std::move(label);
    field.tooltip = std::move(tooltip);
    field.minimum = minimum;
    field.maximum = maximum;
    field.defaultNumber = value;
    return field;
}

ae::GraphField TextField(std::string name, std::string label, std::string tooltip, std::string value) {
    ae::GraphField field;
    field.kind = ae::GraphField::Kind::Text;
    field.name = std::move(name);
    field.label = std::move(label);
    field.tooltip = std::move(tooltip);
    field.defaultText = std::move(value);
    return field;
}

class NodeType final : public ae::GraphNodeType {
public:
    [[nodiscard]] std::string Name() const override {
        return std::string(kPoseSearchNodeType);
    }
    /// Every setting an author usually sets (see `PoseSearchFields`); a setting the file holds that is not here, such as
    /// `bind.<channel>` or `category.<id>`, is shown by the editor as it is.
    [[nodiscard]] std::vector<ae::GraphField> Fields(const ae::GraphNode& node) const override {
        if (LoadedDatabases()->Count() == 0U) {
            static_cast<void>(LoadProjectDatabases());
        }
        std::vector<ae::GraphField> fields;
        constexpr auto mode = "movement.input";
        constexpr auto stock = "Auto (Player Controller)";
        auto input = ChoiceField(mode,"Movement Input","Use the stock Player Controller or existing graph parameters.",{"Manual",stock});
        input.defaultText = "Manual";
        std::string selected;
        const bool hasControllerHost = ae::Plugin::Graph() &&
            ae::Plugin::Graph()->header.version >= AE_GRAPH_CONTROLLER_MOTION_VERSION;
        const bool automatic = node.Text(mode, selected) && selected == stock;
        std::string pickedPreset;
        const bool usePreset=automatic && node.Text("turn.preset",pickedPreset) &&
            !pickedPreset.empty() && pickedPreset!=kLegacyTurnPreset;
        const bool hasProfiles = std::ranges::any_of(
            std::array{"turn.walk","turn.run","turn.sprint"},[&](const char* key) {
                std::string value;
                return node.Text(key,value) && value.find_first_not_of(" \t\r\n") != std::string::npos;
            });
        const auto hide = [&](std::string_view name) {
            ae::GraphField hidden;
            hidden.name = name;
            hidden.kind = ae::GraphField::Kind::Hidden;
            fields.push_back(std::move(hidden));
        };
        for (const SearchField& source : PoseSearchFields()) {
            if (source.name == "stop.entry") {
                if (hasControllerHost || automatic) fields.push_back(std::move(input));
                if (automatic) {
                    std::string db;
                    static_cast<void>(node.Text("database",db));
                    std::vector<std::string> clips;
                    std::vector<std::string> presets{std::string(kLegacyTurnPreset)};
                    if (const auto entry = LoadedDatabases()->Find(db)) {
                        for (const auto& preset : entry->turnPresets) presets.push_back(preset.id);
                        for (const auto& clip : entry->database->Clips()) {
                            if (clip.mirrored || clip.speed != 1.F) continue;
                            if (!clip.looping) clips.push_back(clip.id);
                        }
                    }
                    fields.push_back(ChoiceField("auto.start","Movement Start","Non-looping in-place start clip.",clips));
                    fields.push_back(TextField("auto.startCurve","Start distance curve","Source seconds:travelled metres from 0:0.",{}));
                    fields.push_back(ChoiceField("auto.stop","Movement Stop","Non-looping in-place braking clip.",clips));
                    fields.push_back(TextField("auto.stopCurve","Stop distance curve","Source seconds:remaining metres, ending at zero.",{}));
                    fields.push_back(NumberField("auto.minSpeed","Movement threshold","Minimum grounded move speed (metres per second).",.05,30,.8));
                    auto profilePicker=ChoiceField("turn.preset","Turn Profile",
                        "Choose a named profile saved in this Pose Database. Legacy keeps existing node fields.",presets);
                    profilePicker.defaultText=kLegacyTurnPreset;
                    fields.push_back(std::move(profilePicker));
                    if (!hasProfiles && !usePreset) {
                        fields.push_back(ChoiceField("auto.left","Pivot Left","Non-looping in-place left cut.",clips));
                        fields.push_back(ChoiceField("auto.right","Pivot Right","Non-looping in-place right cut.",clips));
                        fields.push_back(NumberField("auto.release","Pivot release","Authored push-off time in seconds.",.05,5,.42));
                        fields.push_back(NumberField("auto.enter","Pivot angle","Minimum cut angle in degrees.",30,149,60));
                        fields.push_back(NumberField("auto.rearm","Pivot rearm","Return inside this angle before another cut.",0,148,35));
                        fields.push_back(NumberField("auto.maximum","Pivot maximum","Largest cut angle for the simple unprofiled preset.",31,150,120));
                    } else {
                        for (const auto* key : {"auto.left","auto.right","auto.release","auto.enter","auto.rearm","auto.maximum"}) hide(key);
                    }
                    fields.push_back(NumberField("auto.rate","Distance rate cap","Maximum Movement Start and Stop clip rate.",.01,16,2));
                    fields.push_back(NumberField("auto.stopTolerance","Stop tolerance","Remaining metres treated as zero.",.001,.05,.005));
                    if (usePreset) {
                        for (const auto* key : {"turn.walk","turn.run","turn.sprint","turn.rearSide","turn.seam",
                                               "turn.rearm","turn.rate","turn.settle"}) hide(key);
                    } else {
                        constexpr const char* rows = "min angle; max angle; min m/s; max m/s; left clip ID; right clip ID; plant seconds (0 for side cut); release seconds. For side-cut distance sync, optionally append left and right seconds:metres curves. Separate profiles with |.";
                        fields.push_back(TextField("turn.walk","Walk Turn Profiles",rows,{}));
                        fields.push_back(TextField("turn.run","Run Turn Profiles",rows,{}));
                        fields.push_back(TextField("turn.sprint","Sprint Turn Profiles",rows,{}));
                        auto rear = ChoiceField("turn.rearSide","Rear seam side","Stable left or right clip choice for near-exact 180 degree intent.",{"Left","Right"});
                        rear.defaultText = "Left";
                        fields.push_back(std::move(rear));
                        fields.push_back(NumberField("turn.seam","Rear seam width","Degrees from 180 where the fixed rear side wins.",0,30,8));
                        fields.push_back(NumberField("turn.rearm","Turn rearm angle","Alignment needed before another profiled turn.",0,90,25));
                        fields.push_back(NumberField("turn.settle","Turn settle (s)","Pose-only settle after releasing a turn. Zero uses the graph Blend time.",0,1,.24));
                        fields.push_back(NumberField("turn.rate","Turn rate cap","Maximum clip rate for turns synced to measured travel or braking.",.01,16,4));
                    }
                } else {
                    for (const auto* key : {"auto.start","auto.startCurve","auto.stop","auto.stopCurve","auto.left","auto.right",
                           "auto.release","auto.minSpeed","auto.enter","auto.rearm","auto.maximum","auto.rate","auto.stopTolerance",
                           "turn.preset","turn.walk","turn.run","turn.sprint","turn.rearSide","turn.seam","turn.rearm","turn.rate","turn.settle"})
                        hide(key);
                }
            }
            if (automatic && (source.name == "stop.entry" || source.name == "start.distance" ||
                source.name == "pivot.motion" || (source.name.starts_with("predict.") && source.name != "predict.halflife") ||
                source.name.starts_with("path.") || source.name == "movement.velocity")) {
                hide(source.name);
                continue;
            }
            const std::string name(source.name);
            const std::string label(source.label);
            const std::string tooltip(source.tooltip);
            switch (source.kind) {
            case SearchFieldKind::Number:
                fields.push_back(NumberField(name, label, tooltip, source.minimum, source.maximum, source.defaultNumber));
                fields.back().step = source.step;
                break;
            case SearchFieldKind::Switch: {
                ae::GraphField field;
                field.kind = ae::GraphField::Kind::Bool;
                field.name = name;
                field.label = label;
                field.tooltip = tooltip;
                field.defaultNumber = source.defaultNumber;
                fields.push_back(std::move(field));
                break;
            }
            case SearchFieldKind::Text:
                fields.push_back(TextField(name, label, tooltip, {}));
                break;
            case SearchFieldKind::Database:
                fields.push_back(DatabaseField(name, label, tooltip));
                break;
            case SearchFieldKind::Router:
                fields.push_back(ChoiceField(name, label, tooltip, LoadedRouters()->Ids()));
                break;
            case SearchFieldKind::TraversalRules:
                fields.push_back(ChoiceField(name, label, tooltip, LoadedTraversals()->Ids()));
                break;
            case SearchFieldKind::EnvironmentProfile:
                fields.push_back(ChoiceField(name, label, tooltip, LoadedEnvironments()->Ids()));
                break;
            }
        }
        return fields;
    }
    [[nodiscard]] std::string Validate(const ae::GraphNode& node) const override {
        EnsureDatabase(node);
        if (std::string problem = ProfileProblem(node); !problem.empty()) {
            return problem;
        }
        return ValidatePoseSearchSettings(ReadSettings(node), *LoadedDatabases(), SearchSettings{}, LoadedRouters().get(), LoadedTraversals().get());
    }
    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Create(const ae::GraphNode& node) const override {
        EnsureDatabase(node);
        if (!ProfileProblem(node).empty()) {
            return nullptr;
        }
        std::unique_ptr<PoseSearchNode> made = CreatePoseSearchNode(ReadSettings(node), LoadedDatabases(), SearchSettings{}, LoadedRouters(), LoadedTraversals());
        if (!made) {
            return nullptr;
        }
        return std::make_unique<Instance>(std::move(made));
    }

};

// A connected Motion Matching node reads this source's settings through the
// graph host. The source owns no playback instance and emits no animation pose.
class TrajectoryNodeType final : public ae::GraphNodeType {
public:
    [[nodiscard]] std::string Name() const override { return "posedrive.trajectory"; }

    [[nodiscard]] std::vector<ae::GraphField> Fields(const ae::GraphNode& node) const override {
        auto source = ChoiceField("trajectory", "Source", "Choose where the predicted movement comes from.",
                                  {"Player Controller", "Graph Velocity"});
        source.defaultText = "Player Controller";
        std::vector<ae::GraphField> fields;
        fields.push_back(std::move(source));

        std::string mode;
        if (node.Text("trajectory", mode) && mode == "Graph Velocity") {
            fields.push_back(TextField("predict.velocity", "Velocity Parameter",
                                       "Local-space Vector3 velocity in metres per second.", {}));
        } else {
            ae::GraphField hidden;
            hidden.kind = ae::GraphField::Kind::Hidden;
            hidden.name = "predict.velocity";
            fields.push_back(std::move(hidden));
        }
        fields.push_back(NumberField("predict.halflife", "Trajectory Response (s)",
                                     "Time for the velocity error to halve.", .01, 5., .30));
        fields.push_back(ae::GraphField{ae::GraphField::Kind::Bool,"trajectory.swing","Swing trajectory search",
            "Use five controller forecasts for motion matching on a compatible pose schema.",0,1,1,0,{},{}});
        fields.push_back(ae::GraphField{ae::GraphField::Kind::Bool,"trajectory.show","Show floor trajectory",
            "Draw or hide the five points in the viewport.",0,1,1,1,{},{}});
        return fields;
    }

    [[nodiscard]] std::string Validate(const ae::GraphNode& node) const override {
        std::string mode;
        static_cast<void>(node.Text("trajectory", mode));
        if (mode == "Graph Velocity") {
            std::string parameter;
            if (!node.Text("predict.velocity", parameter) || parameter.empty())
                return "Choose a Vector3 Velocity Parameter for Graph Velocity";
        } else if (!mode.empty() && mode != "Player Controller") {
            return "Choose Player Controller or Graph Velocity for Source";
        }
        // Settings are persisted as floats, including the lower bound.
        const auto response = static_cast<float>(node.NumberOr("predict.halflife", .30));
        if (!(response >= .01F && response <= 5.F)) return "Trajectory Response must be between 0.01 and 5 seconds";
        return {};
    }

    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Create(const ae::GraphNode&) const override {
        return nullptr; // Data source: its consumer reads it, never evaluates it as a pose.
    }
};

// The focused locomotion authoring entry point, backed by the same solver as
// the advanced Pose Search node. Existing graphs keep their saved type/settings.
class MotionMatchingNodeType final : public ae::GraphNodeType {
public:
    [[nodiscard]] std::string Name() const override { return std::string(kMotionMatchingNodeType); }

    [[nodiscard]] std::vector<ae::GraphField> BasicFields() const {
        if (LoadedDatabases()->Count() == 0U) static_cast<void>(LoadProjectDatabases());
        auto trajectory = ChoiceField("trajectory", "Trajectory", "Predict from the Player Controller or read a graph velocity.",
                                      {"Player Controller", "Graph Velocity"});
        trajectory.defaultText = "Player Controller";
        return {
            DatabaseField("database", "Pose Database", "Built database of searchable locomotion frames."),
            std::move(trajectory),
            NumberField("predict.halflife", "Trajectory Response (s)", "Time for the velocity error to halve.", .01, 5., .30),
            NumberField("blend", "Blend Time (s)", "Blend from the continuing pose when a new frame wins.", 0., 2., .20),
            NumberField("searchInterval", "Search Interval (s)", "Delay between regular searches.", 0., 2., .10)
        };
    }

    [[nodiscard]] std::vector<ae::GraphField> Fields(const ae::GraphNode& node) const override {
        auto fields = BasicFields();
        std::string source;
        if (node.Text("trajectory", source) && source == "Graph Velocity")
            fields.insert(fields.begin()+2, TextField("predict.velocity", "Velocity Parameter",
                "Local-space Vector3 velocity, in metres per second.", {}));
        else {
            ae::GraphField hidden;
            hidden.kind=ae::GraphField::Kind::Hidden;
            hidden.name="predict.velocity";
            fields.push_back(std::move(hidden));
        }
        return fields;
    }

    [[nodiscard]] std::string Validate(const ae::GraphNode& node) const override {
        EnsureDatabase(node);
        std::vector<NodeSetting> settings;
        if (auto problem=Resolve(node,settings); !problem.empty()) return problem;
        return ValidatePoseSearchSettings(settings,*LoadedDatabases(),SearchSettings{});
    }

    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Create(const ae::GraphNode& node) const override {
        EnsureDatabase(node);
        std::vector<NodeSetting> settings;
        if (!Resolve(node,settings).empty()) return nullptr;
        auto made=CreatePoseSearchNode(settings,LoadedDatabases(),SearchSettings{});
        return made ? std::make_unique<Instance>(std::move(made)) : nullptr;
    }

private:
    static std::string Resolve(const ae::GraphNode& node, std::vector<NodeSetting>& out) {
        std::string db, mode, parameter;
        if (!node.Text("database", db) || db.empty()) return "Choose a built Pose Database";
        static_cast<void>(node.Text("trajectory", mode));
        out.push_back(NodeSetting{"database", SettingKind::Text, 0.F, std::move(db)});
        if (mode.empty() || mode=="Player Controller") {
            const auto* graph=ae::Plugin::Graph();
            if (!graph || graph->header.version<AE_GRAPH_CONTROLLER_MOTION_VERSION)
                return "Player Controller trajectory needs the controller motion host; choose Graph Velocity instead";
            out.push_back(NodeSetting{"movement.input",SettingKind::Text,0.F,"Auto (Player Controller)"});
            out.push_back(NodeSetting{"history.controller",SettingKind::Bool,1.F,{}});
            out.push_back(NodeSetting{"trajectory.swing",SettingKind::Bool,
                static_cast<float>(node.NumberOr("trajectory.swing",0.0)),{}});
            out.push_back(NodeSetting{"motion.context",SettingKind::Bool,1.F,{}});
        } else if (mode=="Graph Velocity") {
            if (!node.Text("predict.velocity", parameter) || parameter.empty())
                return "Choose a Vector3 Velocity Parameter for Graph Velocity";
            out.push_back(NodeSetting{"predict.velocity",SettingKind::Text,0.F,std::move(parameter)});
        } else return "Choose Player Controller or Graph Velocity for Trajectory";
        out.push_back(NodeSetting{"predict.halflife",SettingKind::Float,
                                  static_cast<float>(node.NumberOr("predict.halflife",.30)),{}});
        out.push_back(NodeSetting{"blend",SettingKind::Float,static_cast<float>(node.NumberOr("blend",.20)),{}});
        out.push_back(NodeSetting{"searchInterval",SettingKind::Float,
                                  static_cast<float>(node.NumberOr("searchInterval",.10)),{}});
        return {};
    }
};

RoleSettings ReadRoleSettings(const ae::GraphNode& node) {
    RoleSettings settings;
    static_cast<void>(node.Text("interaction.set", settings.set));
    if (std::string parameters; node.Text("interaction.parameters", parameters) && !parameters.empty()) {
        settings.parameters = std::move(parameters);
    }
    settings.driftSeconds = static_cast<float>(node.NumberOr("interaction.drift", settings.driftSeconds));
    settings.fadeSeconds = static_cast<float>(node.NumberOr("interaction.fade", settings.fadeSeconds));
    return settings;
}

class RoleInstance final : public ae::GraphNodeInstance {
public:
    explicit RoleInstance(RolePlayer player) : m_player(std::move(player)) {}
    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Clone() const override {
        return std::make_unique<RoleInstance>(m_player);
    }
    [[nodiscard]] bool Step(const ae::GraphContext& context, const AeGraphStep& step, AeGraphPlayback& out) override {
        RoleInput input;
        input.playing = step.playing != 0;
        input.playingClip = step.playingClip;
        input.playingTimeSeconds = step.playingTimeSeconds;
        input.numberParameter = [&context](const std::string& name, double& value) { return context.Number(name.c_str(), value); };
        const std::optional<Playback> change = m_player.Step(input);
        if (!change) {
            return false;
        }
        out.clip = change->clip;
        out.timeSeconds = change->timeSeconds;
        out.speed = change->speed;
        out.loop = change->loop ? 1 : 0;
        out.fadeSeconds = change->fadeSeconds;
        return true;
    }
    [[nodiscard]] std::string Explain() const override {
        return m_player.Explain();
    }

private:
    RolePlayer m_player;
};

/// The node that plays one role of an interaction while the game says the pair is on.
class RoleNodeType final : public ae::GraphNodeType {
public:
    [[nodiscard]] std::string Name() const override {
        return std::string(kInteractionRoleNodeType);
    }
    /// The only thing an author chooses is the interaction: its roles and its animation library are in it, and the role
    /// a character plays comes from the game at run time (the graph number `interaction.role`).
    [[nodiscard]] std::vector<ae::GraphField> Fields(const ae::GraphNode& node) const override {
        auto ids = ProjectInteractionVariantAssetIds();
        if (LoadedInteractions()->Count() == 0U && ids.empty()) {
            static_cast<void>(LoadProjectDatabases());
            ids = ProjectInteractionVariantAssetIds();
        }
        for (const auto& set : LoadedInteractions()->All()) {
            if (std::ranges::find(ids, set->id) == ids.end()) {
                ids.push_back(set->id);
            }
        }
        std::ranges::sort(ids);
        std::vector<ae::GraphField> fields{ChoiceField("interaction.set", "Interaction",
            "The Interaction asset this character plays a role of", std::move(ids))};
        std::string id;
        if (node.Text("interaction.set", id)) {
            if (const auto asset = FindProjectInteractionVariants(id)) {
                std::vector<std::string> variants;
                for (const auto& variant : asset->variants) {
                    variants.push_back(variant.pair.id);
                }
                if (variants.size() > 1U) {
                    fields.push_back(ChoiceField("interaction.variant", "Variant",
                                                 "Which ordinary or directed variant this node uses", std::move(variants)));
                }
            }
        }
        return fields;
    }
    [[nodiscard]] std::string Validate(const ae::GraphNode& node) const override {
        return Resolve(node).problem;
    }
    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Create(const ae::GraphNode& node) const override {
        const Resolved resolved = Resolve(node);
        if (!resolved.problem.empty()) {
            return nullptr;
        }
        RoleSettings settings = resolved.settings;
        settings.role = "interaction";
        if (resolved.directed) {
            ClipPicker pick = [set = resolved.directed, names = resolved.names, parameters = settings.parameters,
                               variant = resolved.directedVariant](const NumberByName& number, std::string& note) {
                return PickTakedownClip(*set, parameters, [&names](const std::string& id) { return ClipOfName(names, id); },
                                        number, note, variant);
            };
            return std::make_unique<RoleInstance>(RolePlayer(std::move(settings), std::move(pick)));
        }
        const std::shared_ptr<const InteractionSet> set = resolved.set;
        const std::vector<ClipName> names = resolved.names;
        const std::string parameters = settings.parameters;
        ClipPicker pick = [set, names, parameters](const NumberByName& number, std::string& note) {
            return PickInteractionClip(*set, parameters, [&names](const std::string& id) { return ClipOfName(names, id); }, number, note);
        };
        return std::make_unique<RoleInstance>(RolePlayer(std::move(settings), std::move(pick)));
    }

private:
    struct Resolved final {
        std::string problem;
        RoleSettings settings;
        std::shared_ptr<const InteractionSet> set;
        std::shared_ptr<const TakedownSet> directed;
        std::string directedVariant;
        std::vector<ClipName> names;
    };
    static Resolved Resolve(const ae::GraphNode& node) {
        Resolved resolved;
        resolved.settings = ReadRoleSettings(node);
        auto asset = FindProjectInteractionVariants(resolved.settings.set);
        if (!resolved.settings.set.empty() && !asset && LoadedInteractions()->Find(resolved.settings.set) == nullptr) {
            static_cast<void>(LoadProjectDatabases());
            asset = FindProjectInteractionVariants(resolved.settings.set);
        }
        if (asset) {
            std::string selection;
            static_cast<void>(node.Text("interaction.variant", selection));
            const auto* variant = FindInteractionGraphVariant(*asset, selection);
            if (variant == nullptr) {
                resolved.problem = selection.empty() ? "choose an Interaction variant" : "the selected Interaction variant could not be found";
                return resolved;
            }
            InteractionSet selected = variant->pair;
            selected.id = asset->id;
            selected.library = asset->library;
            if (variant->directed) {
                TakedownSet projection;
                if (!ProjectDirectedInteractions(*asset, projection)) {
                    resolved.problem = "the directed Interaction has no valid playback rows";
                    return resolved;
                }
                resolved.directed = std::make_shared<const TakedownSet>(std::move(projection));
                resolved.directedVariant = variant->pair.id;
                std::string custom;
                if (!node.Text("interaction.parameters", custom) || custom.empty()) {
                    // Keep the established session-number prefix unless the graph supplies a custom one.
                    resolved.settings.parameters = TakedownRoleSettings{}.parameters;
                }
            }
            resolved.set = std::make_shared<const InteractionSet>(std::move(selected));
        } else {
            resolved.set = LoadedInteractions()->Find(resolved.settings.set);
        }
        if (resolved.set != nullptr && !resolved.set->library.empty()) {
            resolved.names = ReadLibraryClipNames(resolved.set->library);
        }
        const auto clipOf = [&names = resolved.names](const std::string& id) { return ClipOfName(names, id); };
        if (asset) {
            InteractionLibrary single;
            resolved.problem = single.Set(*resolved.set);
            if (resolved.problem.empty()) resolved.problem = ValidateInteractionNode(resolved.settings, single, clipOf);
        } else {
            resolved.problem = ValidateInteractionNode(resolved.settings, *LoadedInteractions(), clipOf);
        }
        return resolved;
    }
};

TakedownRoleSettings ReadLegacyInteractionRoleSettings(const ae::GraphNode& node) {
    TakedownRoleSettings settings;
    static_cast<void>(node.Text("takedown.set", settings.set));
    if (std::string parameters; node.Text("takedown.parameters", parameters) && !parameters.empty()) {
        settings.parameters = std::move(parameters);
    }
    settings.driftSeconds = static_cast<float>(node.NumberOr("takedown.drift", settings.driftSeconds));
    settings.fadeSeconds = static_cast<float>(node.NumberOr("takedown.fade", settings.fadeSeconds));
    return settings;
}

/// Compatibility node for the legacy graph ID and its saved settings.
class LegacyInteractionRoleNodeType final : public ae::GraphNodeType {
public:
    [[nodiscard]] std::string Name() const override {
        return std::string(kTakedownRoleNodeType);
    }
    [[nodiscard]] bool OfferedInPalette() const noexcept override { return false; }
    /// The only thing an author chooses is the interaction: its rows, its sides and its animation library are in it, and the
    /// row and the side a character plays come from the game at run time (graph numbers).
    [[nodiscard]] std::vector<ae::GraphField> Fields(const ae::GraphNode&) const override {
        auto sets = ProjectDirectedSetIds();
        if (sets.empty()) {
            static_cast<void>(LoadProjectDatabases());
            sets = ProjectDirectedSetIds();
        }
        return {ChoiceField("takedown.set", "Interaction", "The directed Interaction bound to this saved node", std::move(sets))};
    }
    [[nodiscard]] std::string Validate(const ae::GraphNode& node) const override {
        const Resolved resolved = Resolve(node);
        return resolved.problem;
    }
    [[nodiscard]] std::unique_ptr<ae::GraphNodeInstance> Create(const ae::GraphNode& node) const override {
        const Resolved resolved = Resolve(node);
        if (!resolved.problem.empty()) {
            return nullptr;
        }
        RoleSettings settings;
        settings.set = resolved.settings.set;
        settings.role = "takedown";
        settings.parameters = resolved.settings.parameters;
        settings.driftSeconds = resolved.settings.driftSeconds;
        settings.fadeSeconds = resolved.settings.fadeSeconds;
        const std::shared_ptr<const TakedownSet> set = resolved.set;
        const std::vector<ClipName> names = resolved.names;
        const std::string parameters = settings.parameters;
        ClipPicker pick = [set, names, parameters](const NumberByName& number, std::string& note) {
            return PickTakedownClip(*set, parameters, [&names](const std::string& id) { return ClipOfName(names, id); }, number, note);
        };
        return std::make_unique<RoleInstance>(RolePlayer(std::move(settings), std::move(pick)));
    }

private:
    struct Resolved final {
        std::string problem;
        TakedownRoleSettings settings;
        std::shared_ptr<const TakedownSet> set;
        std::vector<ClipName> names;
    };
    static Resolved Resolve(const ae::GraphNode& node) {
        Resolved resolved;
        resolved.settings = ReadLegacyInteractionRoleSettings(node);
        resolved.set = FindProjectDirectedSet(resolved.settings.set);
        if (!resolved.settings.set.empty() && !resolved.set) {
            static_cast<void>(LoadProjectDatabases());
            resolved.set = FindProjectDirectedSet(resolved.settings.set);
        }
        if (resolved.set != nullptr && !resolved.set->library.empty()) {
            resolved.names = ReadLibraryClipNames(resolved.set->library);
        }
        const std::vector<ClipName>& names = resolved.names;
        TakedownLibrary selected;
        if (resolved.set) {
            resolved.problem = selected.Set(*resolved.set);
        }
        if (resolved.problem.empty()) {
            resolved.problem = ValidateTakedownNode(resolved.settings, selected, [&names](const std::string& id) { return ClipOfName(names, id); });
        }
        return resolved;
    }
};

} // namespace

std::shared_ptr<PoseDatabaseLibrary> LoadedDatabases() {
    static const std::shared_ptr<PoseDatabaseLibrary> library = std::make_shared<PoseDatabaseLibrary>();
    return library;
}

std::shared_ptr<RouterLibrary> LoadedRouters() {
    static const std::shared_ptr<RouterLibrary> library = std::make_shared<RouterLibrary>();
    return library;
}

std::shared_ptr<TraversalLibrary> LoadedTraversals() {
    static const std::shared_ptr<TraversalLibrary> library = std::make_shared<TraversalLibrary>();
    return library;
}

std::shared_ptr<EnvironmentLibrary> LoadedEnvironments() {
    static const std::shared_ptr<EnvironmentLibrary> library = std::make_shared<EnvironmentLibrary>();
    return library;
}

std::shared_ptr<InteractionLibrary> LoadedInteractions() {
    static const std::shared_ptr<InteractionLibrary> library = std::make_shared<InteractionLibrary>();
    return library;
}

std::shared_ptr<TakedownLibrary> LoadedLegacyInteractions() {
    static const std::shared_ptr<TakedownLibrary> library = std::make_shared<TakedownLibrary>();
    return library;
}

bool RegisterPoseSearchGraphNode() {
    return ae::RegisterGraphNodeType(std::make_shared<NodeType>()) &&
           ae::RegisterGraphNodeType(std::make_shared<MotionMatchingNodeType>()) &&
           ae::RegisterGraphNodeType(std::make_shared<TrajectoryNodeType>()) &&
           ae::RegisterGraphNodeType(std::make_shared<RoleNodeType>()) &&
           ae::RegisterGraphNodeType(std::make_shared<LegacyInteractionRoleNodeType>());
}

} // namespace AE::PoseDrive
