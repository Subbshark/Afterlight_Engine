// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "ae_graph.h"

#include <cstdint>
#include <string>

namespace AE::MotionRig::Nodes {

AeGraphNodeType MakeArmNode(bool anchored);
AeGraphNodeType MakePlantedTurnNode();
AeGraphNodeType MakeEyeFocusNode();
AeGraphNodeType MakeGripNode(bool sceneProp);

std::uint32_t Copy(const char *text, char *out, std::uint32_t capacity);
float Number(const AeGraphNodeView *node, const char *key, float fallback);
std::string Text(const AeGraphNodeView *node, const char *key, const char *fallback);
std::int32_t Step(void *, void *, const AeGraphStepContext *, const AeGraphStep *, AeGraphPlayback *);
void GuideKeys(AeGraphTargetGuide &out);

} // namespace AE::MotionRig::Nodes
