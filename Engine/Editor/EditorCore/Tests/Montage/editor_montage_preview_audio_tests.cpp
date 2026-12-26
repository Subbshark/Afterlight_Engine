// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <variant>

#include "Support/test_scratch.h"
#include "audio_asset.h"
#include "audio_system.h"
#include "editor_montage_preview_audio.h"
#include "motion_montage_editing.h"
#include "null_audio_device.h"

namespace AE::Editor {
namespace {

using Scene::MontageEvent;
using Asset::MontageNotifyKind;

struct PreviewFixture : ::testing::Test {
    std::filesystem::path dir = Tests::MakeTestCaseDirectory();
    std::filesystem::path content = [&] {
        const auto path = dir / "CustomContent";
        std::filesystem::create_directories(path / "Sounds");
        return path;
    }();
    Audio::NullAudioDevice device;
    Audio::AudioSystem audio{device, dir, content};
    MontagePreviewAudio preview;

    void SetUp() override {
        Asset::AudioAsset clip;
        clip.channels = 1;
        clip.sampleRate = 48000;
        clip.samples = {0.0F, 0.1F, 0.0F, -0.1F};
        ASSERT_TRUE(Asset::SaveAudioAsset(clip, content / "Sounds" / "Cue.audio"));
    }

    void TearDown() override {
        preview.StopAll(audio);
    }

    MontageEvent Sound(MontageEvent::Kind kind = MontageEvent::Kind::Notify,
                       const std::string& path = "Sounds/Cue.audio") {
        Asset::MontageNotifyAction action;
        action.kind = MontageNotifyKind::Sound;
        action.asset = path;
        action.volume = 0.35F;
        return {kind, "cue", action, 0};
    }

    std::size_t PlayCount() const {
        return std::count_if(device.GetRecordedCalls().begin(), device.GetRecordedCalls().end(),
            [](const Audio::RecordedAudioCall& call) {
                return std::holds_alternative<Audio::PlayVoiceCall>(call);
            });
    }
};

TEST_F(PreviewFixture, TimelineCrossingNativeAudioCuePlaysExactlyOnceWithoutRig) {
    Asset::MotionMontageAsset montage;
    Asset::AddMontageSegment(montage, Asset::AssetGuid{500}, 1.0);
    montage.blendInSeconds = 0.0;
    montage.blendOutSeconds = 0.0;
    auto notify = Asset::AddMontageNotify(montage, "cue", 0.2, 0);
    montage.notifies[notify].action = Sound().action;
    Scene::MontagePlayback playback;
    ASSERT_TRUE(Scene::StartMontage(montage, playback));
    std::vector<MontageEvent> events;
    Scene::StepMontage(montage, playback, 0.1, events);
    preview.Run(audio, events);
    EXPECT_EQ(PlayCount(), 0U);
    events.clear();
    Scene::StepMontage(montage, playback, 0.15, events);
    audio.SetListenerPosition({1000.0F, 1000.0F, 1000.0F});
    preview.Run(audio, events);
    ASSERT_EQ(PlayCount(), 1U);
    ASSERT_EQ(preview.VoiceCount(), 1U);
    auto params = std::find_if(device.GetRecordedCalls().begin(), device.GetRecordedCalls().end(),
        [](const Audio::RecordedAudioCall& call) { return std::holds_alternative<Audio::SetVoiceParamsCall>(call); });
    ASSERT_NE(params, device.GetRecordedCalls().end());
    EXPECT_NEAR(std::get<Audio::SetVoiceParamsCall>(*params).params.gain, 0.35F, 1e-5F);
    EXPECT_FLOAT_EQ(std::get<Audio::SetVoiceParamsCall>(*params).params.pan, 0.0F);
    events.clear();
    Scene::StepMontage(montage, playback, 1.0, events);
    preview.Run(audio, events);
    EXPECT_EQ(PlayCount(), 1U);
    EXPECT_EQ(preview.VoiceCount(), 1U) << "natural end lets a one-shot tail finish";
}

TEST_F(PreviewFixture, NotifyStateSoundStartsOnlyAtBeginAndIgnoresVfx) {
    auto vfx = Sound();
    vfx.action.kind = MontageNotifyKind::Vfx;
    const std::vector events{Sound(MontageEvent::Kind::NotifyBegin), vfx,
                             Sound(MontageEvent::Kind::NotifyEnd),
                             Sound(MontageEvent::Kind::Ended)};
    preview.Run(audio, events);
    EXPECT_EQ(PlayCount(), 1U);
    EXPECT_EQ(preview.VoiceCount(), 1U);
}

TEST_F(PreviewFixture, PrunesCompletedVoicesAndStopAllLeavesOtherSourcesAlone) {
    Audio::AudioSourceDesc unrelated;
    unrelated.audioAssetPath = "Sounds/Cue.audio";
    const auto other = audio.CreateSource(unrelated);
    ASSERT_NE(other, Audio::kInvalidVoiceHandle);
    ASSERT_TRUE(audio.Play(other));
    const std::vector events{Sound(), Sound()};
    preview.Run(audio, events);
    ASSERT_EQ(device.GetLiveVoiceCount(), 3U);
    auto it = std::find_if(device.GetRecordedCalls().rbegin(), device.GetRecordedCalls().rend(),
        [](const Audio::RecordedAudioCall& call) { return std::holds_alternative<Audio::PlayVoiceCall>(call); });
    ASSERT_NE(it, device.GetRecordedCalls().rend());
    const auto finished = std::get<Audio::PlayVoiceCall>(*it).voice;
    ASSERT_TRUE(audio.Stop(finished));
    preview.Prune(audio);
    EXPECT_EQ(preview.VoiceCount(), 1U);
    preview.StopAll(audio);
    EXPECT_FALSE(preview.HasVoices());
    EXPECT_EQ(device.GetLiveVoiceCount(), 1U);
    EXPECT_EQ(audio.GetSourceState(other), Audio::VoicePlaybackState::Playing);
    audio.DestroySource(other);
}

TEST_F(PreviewFixture, MissingAssetReportsFailureWithoutLeakingVoice) {
    const std::vector events{Sound(MontageEvent::Kind::Notify, "Sounds/Missing.audio")};
    int failures = 0;
    preview.Run(audio, events, [&](const auto&) { ++failures; });
    EXPECT_EQ(failures, 1);
    EXPECT_EQ(device.GetLiveVoiceCount(), 0U);
    EXPECT_FALSE(preview.HasVoices());
}

TEST_F(PreviewFixture, VoiceLimitBoundsOverlappingCuesAndResetRecovers) {
    std::vector<MontageEvent> events(MontagePreviewAudio::kMaximumVoices + 1, Sound());
    int failures = 0;
    preview.Run(audio, events, [&](const auto&) { ++failures; });
    EXPECT_EQ(failures, 1);
    EXPECT_EQ(preview.VoiceCount(), MontagePreviewAudio::kMaximumVoices);
    preview.StopAll(audio);
    EXPECT_EQ(device.GetLiveVoiceCount(), 0U);
    events.resize(1);
    preview.Run(audio, events);
    EXPECT_EQ(preview.VoiceCount(), 1U);
}

} // namespace
} // namespace AE::Editor
