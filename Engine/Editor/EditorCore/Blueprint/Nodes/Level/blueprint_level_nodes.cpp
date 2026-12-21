// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "Level/blueprint_level_nodes.h"
#include "blueprint_node_builder.h"

namespace AE::Blueprint::Nodes {

void RegisterLevelBlueprintNodes(std::vector<Asset::BlueprintNodeType>& out) {
    BlueprintNodeBuilder b{out};
    using Pin = BlueprintNodeBuilder::Pin;
    using T = BlueprintNodeBuilder::T;
    b.Event("event_level_start", "On Level Start", std::string{Asset::kLevelStartEvent}, {},
            "play ready begin", "Runs once when this level enters Play");
    out.back().category = "Level";
    out.back().graphs = 0;
    b.Event(std::string{Asset::kLevelInteractNode}, std::string{Asset::kAddLevelInteractLabel}, "level_interact",
            {Pin{"Interactor", T::Object, ""}, Pin{"Area", T::Object, ""}},
            "switch activate interact use area", "Runs only for the selected Interaction Area and the player's Interact action");
    out.back().category = "Level";
    out.back().graphs = 0;
    b.Pure(std::string{Asset::kLevelReferenceNode}, "Add Reference to Selected Object", "World|Level",
           {}, {Pin{"Object", T::Object, ""}},
           {}, "outliner object link reference", "References the selected object in this level only");
    out.back().graphs = 0;
}
}
