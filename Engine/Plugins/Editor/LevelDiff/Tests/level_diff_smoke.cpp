// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "level_diff_model.h"
#include "../Modules/Library/Internal/level_diff_review.h"

#include <cassert>
#include <iostream>

using namespace AE::PluginServices::LevelDiff;
namespace {
const Row& Named(const Report& report, std::string_view name) {
    const auto found = std::find_if(report.rows.begin(), report.rows.end(), [&](const Row& row) { return row.name == name; });
    assert(found != report.rows.end());
    return *found;
}
}
int main() {
    const auto before = Parse(R"({"entities":[
      {"localId":0,"components":{"NameComponent":{"name":"Level"}}},
      {"localId":1,"components":{"NameComponent":{"name":"Group"},"HierarchyComponent":{"parentLocalId":0}}},
      {"localId":2,"components":{"NameComponent":{"name":"Streetlight_07"},"LightComponent":{"intensity":8},
                                "HierarchyComponent":{"parentLocalId":1}}},
      {"localId":3,"components":{"NameComponent":{"name":"Identical"},"HierarchyComponent":{"parentLocalId":2}}},
      {"localId":4,"components":{"NameComponent":{"name":"Trash"}}},
      {"localId":5,"components":{"NameComponent":{"name":"Duplicate"}}},
      {"localId":6,"components":{"NameComponent":{"name":"Duplicate"}}},
      {"localId":7,"components":{"NameComponent":{"name":"Tower"},"HierarchyComponent":{"parentLocalId":1}}},
      {"localId":8,"components":{"NameComponent":{"name":"Before rename"}}}
    ]})");
    const auto after = Parse(R"({"entities":[
      {"localId":0,"components":{"NameComponent":{"name":"Level"}}},
      {"localId":18,"components":{"NameComponent":{"name":"Insert"}}},
      {"localId":33,"components":{"NameComponent":{"name":"Group"},"HierarchyComponent":{"parentLocalId":0}}},
      {"localId":37,"components":{"NameComponent":{"name":"Streetlight_07"},"LightComponent":{"intensity":0},
                                "HierarchyComponent":{"parentLocalId":33}}},
      {"localId":41,"components":{"NameComponent":{"name":"Identical"},"HierarchyComponent":{"parentLocalId":37}}},
      {"localId":42,"components":{"NameComponent":{"name":"Duplicate"}}},
      {"localId":43,"components":{"NameComponent":{"name":"Tower"},"HierarchyComponent":{"parentLocalId":37}}},
      {"localId":44,"components":{"NameComponent":{"name":"After rename"}}}
    ]})");
    assert(before && after);
    const auto report = Compare(*before, *after);
    assert(report && report->added == 2 && report->removed == 2 && report->changed == 2 && report->unmatched == 1);
    const auto& light = Named(*report, "Streetlight_07");
    assert(light.kind == AE_LEVEL_DIFF_CHANGED && light.fields.size() == 1);
    assert(light.fields.front().property == "LightComponent / intensity" && light.fields.front().before == "8" &&
           light.fields.front().after == "0");
    const auto& tower = Named(*report, "Tower");
    assert(tower.fields.size() == 1 && tower.fields.front().before == "\"Group\"" &&
           tower.fields.front().after == "\"Streetlight_07\"");
    assert(Named(*report, "Trash").kind == AE_LEVEL_DIFF_REMOVED);
    assert(Named(*report, "Duplicate").kind == AE_LEVEL_DIFF_UNMATCHED);
    assert(Named(*report, "Before rename").kind == AE_LEVEL_DIFF_REMOVED);
    assert(Named(*report, "After rename").kind == AE_LEVEL_DIFF_ADDED);

    assert(!Parse("{"));
    assert(!Parse(R"({"entities":[{"localId":1,"components":{}},{"localId":1,"components":{}}]})"));
    assert(!Parse(std::string(70, '[') + "0" + std::string(70, ']')));
    assert(!Parse(R"({"entities":[{"localId":-1,"components":{}}]})"));
    const auto none = Parse(R"({"entities":[]})");
    assert(none && Compare(*none, *none)->rows.empty());

    Json large = Json::object();
    large["entities"] = Json::array();
    for (int i = 0; i < 2000; ++i) large["entities"].push_back({
        {"localId", i}, {"components", {{"NameComponent", {{"name", "Obj " + std::to_string(i)}}}}}});
    const auto largeSnapshot = Parse(large.dump());
    assert(largeSnapshot);
    const auto bounded = Compare(*none, *largeSnapshot);
    assert(bounded && bounded->added == 2000 && bounded->rows.size() == kMaxRows);
    Json properties = Json::object();
    for (int i = 0; i < 150; ++i) properties["Property" + std::to_string(i)] = i;
    Row detail;
    Details(detail, "Large", nullptr, &properties, {});
    assert(detail.fields.size() == kMaxFields && detail.omitted != 0);
    std::stop_source cancel;
    cancel.request_stop();
    assert(!Compare(*before, *after, cancel.get_token()));
    assert(!Parse(large.dump(), cancel.get_token()));
    namespace Review = LevelDiffReview;
    const auto words = Review::Terms("  CHANGED\tStreetlight \r ");
    assert(words.size() == 2 && Review::Matches("streetlight 07 light component changed", words));
    assert(!Review::Matches("streetlight 07 removed", words));
    const auto wrapped = Review::PreviewLines("a\xc3\xa9" "b\xe3\x81\x82", 2);
    assert(wrapped.size() == 2 && wrapped[0] == "a\xc3\xa9" && wrapped[1] == "b\xe3\x81\x82");
    assert(Review::PreviewLines("", 5) == std::vector<std::string>{""});
    std::cout << "Level Diff smoke passed: fields, topology, local ID remapping, uncertain identity, limits and cancellation.\n";
}
