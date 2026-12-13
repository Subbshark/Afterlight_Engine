// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include "../Modules/Library/Internal/bookmark_store.h"

#include <cassert>
#include <cstring>
#include <limits>

using namespace Bookmarks;

int main() {
    AeLevelCamera camera{};
    camera.structSize = sizeof(camera);
    std::strcpy(camera.project, "/games/A/Workshop.aeproject");
    std::strcpy(camera.level, "/shared/Workshop.aescene");
    std::strcpy(camera.userData, "preferences");
    camera.pose = {sizeof(AeLevelPose), -5, 2, 9, 2.5F, -2, 1.25F, 1.05F, 1, 2, 1};
    assert(AeValidLevelPose(camera.pose));
    auto bad = camera.pose;
    bad.yaw = std::numeric_limits<float>::quiet_NaN();
    assert(!AeValidLevelPose(bad));
    bad = camera.pose;
    bad.orthographic = 0;
    assert(!AeValidLevelPose(bad)); // automatic projection must be an orthographic axis
    auto views = Views{{"Dock", camera.pose}, {"鳥瞰", camera.pose}};
    assert(Trim("  Dock ") == "Dock");
    assert(!ValidName(" ") && !ValidName("A\nB") && !ValidName(std::string(81, 'a')));
    assert(Duplicate(views, "DOCK") && !Duplicate(views, "Dock", 0));

    Store store;
    assert(store.Load(camera) && store.views.empty() && !fs::exists(File(camera)));
    assert(store.Save(camera, views));
    Store reopened;
    assert(reopened.Load(camera) && reopened.views.size() == 2);
    assert(reopened.views[1].name == "鳥瞰");
    const auto pose = reopened.views[1].pose;
    assert(pose.x == -5 && pose.y == 2 && pose.z == 9 && pose.yaw == 2.5F && pose.pitch == -2 &&
           pose.distance == 1.25F && pose.fovY == 1.05F && pose.orthographic && pose.facing == 2 && pose.automaticOrtho);

    auto other = camera;
    std::strcpy(other.project, "/games/B/Workshop.aeproject");
    Store isolated;
    assert(isolated.Load(other) && isolated.views.empty());
    fs::copy_file(File(camera), File(other));
    assert(!isolated.Load(other) && !isolated.Save(other, {})); // wrong identity, even at the right filename
    other = camera;
    std::strcpy(other.level, "/other/Workshop.aescene");
    assert(isolated.Load(other) && isolated.views.empty());

    views[0].name = "Crate";
    assert(store.Save(camera, views));
    assert(!reopened.Save(camera, {})); // stale writer
    views.erase(views.begin());
    assert(store.Save(camera, views));
    assert(reopened.Load(camera) && reopened.views.size() == 1);
    assert(!store.Save(camera, {{"Bad", bad}}));
    assert(!store.Save(camera, {{"Dock", pose}, {"dock", pose}}));
    assert(!store.Save(camera, Views(kMaxViews + 1, views.front())));
    assert(store.views.size() == 1 && Read(File(camera)) == store.original);

    const auto corrupt = [&](const std::string& input) {
        std::ofstream(File(camera), std::ios::binary) << input;
        assert(!isolated.Load(camera) && !isolated.ready && isolated.views.empty());
        assert(!isolated.Save(camera, views) && fs::file_size(File(camera)) == input.size());
    };
    corrupt("{");
    corrupt(std::string(1000, '['));
    corrupt(std::string(kMaxBytes + 1, ' '));
    auto doc = Json::parse(*store.original);
    for (const auto* field : {"x", "distance", "fovY", "pitch", "facing", "ortho"}) {
        auto invalid = doc;
        invalid["views"][0][field] = 1e30;
        corrupt(invalid.dump());
    }
    doc["version"] = 2;
    corrupt(doc.dump());
    fs::remove(File(camera));
    assert(store.Load(camera));
    fs::remove_all(Path(camera.userData));
    std::ofstream(camera.userData) << "blocked";
    assert(!store.Save(camera, views) && store.views.empty());
}
