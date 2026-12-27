// Copyright (c) 2026 Westward Studio. All Rights Reserved.
#pragma once

#include "i_audio_system.h"
#include "montage_notify_effects.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

namespace AE::Editor {

// The preview owns only its own non-spatial one-shot voices, never scene audio.
// The editor calls StopAll before replacing, seeking or closing the document.
class MontagePreviewAudio final {
public:
    static constexpr std::size_t kMaximumVoices = 64U;

    [[nodiscard]] bool HasVoices() const noexcept { return !m_voices.empty(); }
    [[nodiscard]] std::size_t VoiceCount() const noexcept { return m_voices.size(); }

    void Prune(Audio::IAudioSystem& audio) {
        std::erase_if(m_voices, [&audio](const Audio::VoiceHandle voice) {
            if (audio.GetSourceState(voice) != Audio::VoicePlaybackState::Stopped) return false;
            audio.DestroySource(voice);
            return true;
        });
    }

    void StopAll(Audio::IAudioSystem& audio) {
        for (const Audio::VoiceHandle voice : m_voices) {
            static_cast<void>(audio.Stop(voice));
            audio.DestroySource(voice);
        }
        m_voices.clear();
    }

    // Use the same moment/state-begin dispatch as gameplay, but a separate host with
    // no spatial position or VFX state: sound preview is audible even without a rig.
    void Run(Audio::IAudioSystem& audio, std::span<const Scene::MontageEvent> events,
             const std::function<void(const Asset::MontageNotifyAction&)>& onFailure = {}) {
        if (events.empty()) return;
        Core::MontageNotifyEffects dispatcher;
        Core::MontageNotifyEffects::Host host;
        host.playSound = [this, &audio, &onFailure](const Asset::MontageNotifyAction& action) {
            if (!Play(audio, action) && onFailure) onFailure(action);
        };
        dispatcher.Run(Scene::kInvalidEntity, events, host);
    }

private:
    [[nodiscard]] bool Play(Audio::IAudioSystem& audio, const Asset::MontageNotifyAction& action) {
        if (action.asset.empty() || m_voices.size() >= kMaximumVoices) return false;
        Audio::AudioSourceDesc source;
        source.audioAssetPath = action.asset;
        source.spatial = false;
        source.looping = false;
        source.volume = action.volume;
        const Audio::VoiceHandle voice = audio.CreateSource(source);
        if (voice == Audio::kInvalidVoiceHandle) return false;
        if (!audio.Play(voice)) {
            audio.DestroySource(voice);
            return false;
        }
        m_voices.push_back(voice);
        return true;
    }

    std::vector<Audio::VoiceHandle> m_voices;
};

} // namespace AE::Editor
