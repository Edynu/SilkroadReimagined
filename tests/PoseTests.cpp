#include <doctest/doctest.h>

#include "sr/anim/Pose.h"
#include "sr/assets/Animation.h"

using namespace sr;

namespace {

assets::SkeletonData Skeleton(std::initializer_list<const char*> names) {
    assets::SkeletonData s;
    for (const char* name : names) {
        assets::Bone b;
        b.name = name;
        b.parent = s.bones.empty() ? -1 : 0;
        b.local.rotation = {0, 0, 0, 1};
        b.local.translation = {0, 0, 0};
        s.bones.push_back(b);
    }
    return s;
}

} // namespace

TEST_CASE("a pose given another skeleton maps its mixer's clips onto it") {
    // A walker's slot taken by another body that shares the clip (the tiger's stand on a white tiger): the cycle goes
    // on, its tracks mapped anew; the old mapping's bone 2 lies past the new skeleton's end.
    const assets::SkeletonData big = Skeleton({"Root", "Tail", "Head"});
    const assets::SkeletonData small = Skeleton({"Root", "Head"});
    assets::AnimationData clip;
    clip.loop = true;
    clip.keyTimesMs = {0, 1000};
    for (const char* name : {"Tail", "Head"}) {
        assets::AnimationTrack t;
        t.boneName = name;
        assets::BoneTransform k;
        k.rotation = {0, 0, 0, 1};
        k.translation = {0, 7, 0};
        t.keys = {k, k};
        clip.tracks.push_back(t);
    }

    anim::SkeletonPose pose;
    pose.Init(big);
    pose.SetCycle(&clip, 0.0, 0.0f);
    pose.PlayOnce(&clip, 0.0, 0.0f, 0.0f, false, 1);
    pose.EvaluateMix(100.0, false);
    CHECK(pose.World()[2][3].y == doctest::Approx(7.0f));

    pose.Init(small);
    pose.SetCycle(&clip, 200.0, 0.0f); // the same clip: its clock goes on
    pose.EvaluateMix(300.0, false);
    REQUIRE(pose.World().size() == 2);
    CHECK(pose.World()[1][3].y == doctest::Approx(7.0f)); // Head, now bone 1
}
