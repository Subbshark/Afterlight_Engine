// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "Input/blueprint_input_events.h"

#include "blueprint_node_builder.h"

namespace AE::Blueprint::Nodes {

void RegisterInputEventBlueprintNodes(std::vector<Asset::BlueprintNodeType>& out) {
    using Builder = BlueprintNodeBuilder;
    Builder b{out};
    for (const auto& spec : Asset::kBlueprintInputEvents) {
        const char* const selector = spec.keyboard ? "Key" : "Action";
        b.NamedEvent(std::string{spec.node}, std::string("On ") + selector + (spec.released ? " Released" : " Pressed"),
                     spec.keyboard ? "Input|Key Events" : "Input|Action Events", std::string{spec.event},
                     selector, spec.keyboard ? "E" : "Interact", {Builder::Pin{selector, Builder::T::String, ""}},
                     spec.keyboard ? "keyboard raw key button down up" : "input map remap button down up controller",
                     spec.keyboard ? "The chosen keyboard key on the possessed player; does not consume input"
                                   : "The named input action on the possessed player; follows Input Map bindings");
        out.back().needs = "Player";
        out.back().graphs = static_cast<std::uint8_t>(Asset::BlueprintGraphKind::Object);
    }
}
}
