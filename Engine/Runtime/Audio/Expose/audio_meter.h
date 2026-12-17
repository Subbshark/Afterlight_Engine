// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <atomic>
#include <cstdint>
#include <optional>

namespace AE::Audio {

/// Metering is split the way the rest of the audio module is: this header owns the arithmetic and
/// nothing else, so the numbers a mixer panel shows can be asserted without a sound card, an audio
/// thread or an editor.
///
/// Three decisions are baked in here rather than left to each drawing site:
///
/// 1. The scale is decibels with a floor, because a linear bar spends nine tenths of its width on
///    the top 20 dB and a quiet-but-audible bed reads as "silent".
/// 2. Peak release is rate-limited in dB per second. A peak that simply followed the block maximum
///    would flicker at frame rate; one that decayed linearly in amplitude would look like it fell
///    off a cliff and then crawl.
/// 3. Combining two readings is a power sum, not a max and not a plain sum. A max hides the second
///    voice, a plain sum overstates two uncorrelated sources by 3 dB each time it is applied.
inline constexpr float kAudioMeterFloorDb = -96.0F;
inline constexpr float kAudioMeterCeilingDb = 0.0F;
/// 20 dB in one second: the reading is off the peak almost immediately but still readable to the eye.
inline constexpr float kAudioMeterPeakReleaseDbPerSecond = 20.0F;
/// How much of the past a reading averages over. Short enough to follow a gunshot, long enough that
/// a single silent block never drops the bar to zero.
inline constexpr float kAudioMeterRmsWindowSeconds = 0.3F;

/// One meter value, as it is displayed: a peak that holds and releases, and a windowed average.
/// Both are linear amplitudes in [0, ...]; a device may exceed 1 when voices sum past full scale,
/// which is exactly the case a mixer is supposed to make visible.
struct AudioMeterReading final {
    float peak = 0.0F;
    float rms = 0.0F;

    [[nodiscard]] bool operator==(const AudioMeterReading&) const noexcept = default;
};

inline constexpr AudioMeterReading kSilentAudioMeter{};

/// Max absolute stereo sample before and after the final output guard, and the lowest
/// gain applied to a nonzero sample. This is not an oversampled or hardware measurement.
struct MasterOutputMeterReading final {
    float inputPeak = 0.0F;
    float outputPeak = 0.0F;
    float minimumGain = 1.0F;

    bool operator==(const MasterOutputMeterReading&) const noexcept = default;
};

/// Hold even a one-sample transient long enough for a non-real-time display to see it.
class MasterOutputMeterHold final {
public:
    [[nodiscard]] MasterOutputMeterReading Advance(const MasterOutputMeterReading block,
                                                     const float blockSeconds) noexcept {
        return {Hold(m_input, block.inputPeak, blockSeconds),
                Hold(m_output, block.outputPeak, blockSeconds),
                Hold(m_gain, block.minimumGain, blockSeconds, false)};
    }

private:
    struct Peak {
        float value = 0.0F;
        float holdSeconds = 0.0F;
    };

    static float Hold(Peak& peak, const float value, const float blockSeconds,
                      const bool holdMaximum = true) noexcept {
        if ((holdMaximum ? value >= peak.value : value <= peak.value) || peak.holdSeconds <= blockSeconds) {
            peak = {value, 0.35F};
        } else {
            peak.holdSeconds -= blockSeconds;
        }
        return peak.value;
    }

    Peak m_input, m_output;
    Peak m_gain{1.0F, 0.0F};
};

/// One audio writer and any number of readers. Sequence protects all three fields as a unit.
/// Sequential consistency keeps the protocol valid on ARM as well as x86. The callback never
/// waits for readers; a contended read returns unavailable rather than a torn measurement.
class MasterOutputMeterMailbox final {
public:
    void Publish(const MasterOutputMeterReading reading) noexcept {
        m_sequence.fetch_add(1U);
        m_input.store(reading.inputPeak);
        m_output.store(reading.outputPeak);
        m_minimumGain.store(reading.minimumGain);
        m_published.store(true);
        m_sequence.fetch_add(1U);
    }

    [[nodiscard]] std::optional<MasterOutputMeterReading> Read() const noexcept {
        for (int attempt = 0; attempt < 3; ++attempt) {
            const auto before = m_sequence.load();
            if ((before & 1U) != 0U) continue;
            if (!m_published.load()) return std::nullopt;
            const MasterOutputMeterReading reading{m_input.load(), m_output.load(), m_minimumGain.load()};
            if (before == m_sequence.load()) return reading;
        }
        return std::nullopt;
    }

private:
    static_assert(std::atomic<float>::is_always_lock_free);
    static_assert(std::atomic<std::uint32_t>::is_always_lock_free);
    static_assert(std::atomic<bool>::is_always_lock_free);
    std::atomic<std::uint32_t> m_sequence{0U};
    std::atomic<float> m_input{0.0F}, m_output{0.0F}, m_minimumGain{1.0F};
    std::atomic<bool> m_published{false};
};

/// Linear amplitude to dBFS, floored at kAudioMeterFloorDb so a silent bus reads "-inf dB" on a
/// panel rather than the -inf the logarithm actually returns. Non-finite input is silence, never a
/// NaN that would poison every comparison downstream.
[[nodiscard]] inline float LinearAudioLevelToDecibels(const float linear) noexcept {
    if (!std::isfinite(linear) || linear <= 0.0F) return kAudioMeterFloorDb;
    const float decibels = 20.0F * std::log10(linear);
    return std::isfinite(decibels) ? std::max(decibels, kAudioMeterFloorDb) : kAudioMeterFloorDb;
}

/// dBFS back to a linear amplitude. The inverse of the function above over the range a meter can
/// represent, clamped at both ends so a "-inf" from a panel cannot produce an infinity here.
[[nodiscard]] inline float DecibelsToLinearAudioLevel(const float decibels) noexcept {
    if (!std::isfinite(decibels)) return 0.0F;
    const float clamped = std::clamp(decibels, kAudioMeterFloorDb, kAudioMeterCeilingDb);
    return std::pow(10.0F, clamped / 20.0F);
}

/// Where a reading sits in a 0..1 bar, on the decibel scale: 0 at the floor, 1 at 0 dBFS. This is
/// the only place the mapping lives, so every meter in the editor agrees with every other one.
[[nodiscard]] inline float NormalizedAudioMeterLevel(const float linear) noexcept {
    const float decibels = LinearAudioLevelToDecibels(linear);
    const float span = kAudioMeterCeilingDb - kAudioMeterFloorDb;
    if (!(span > 0.0F)) return 0.0F;
    return std::clamp((decibels - kAudioMeterFloorDb) / span, 0.0F, 1.0F);
}

/// Advances one voice's meter by one mixed block.
///
/// `blockPeak` and `blockMeanSquare` are what the audio thread measured while mixing that block.
/// The peak holds and then releases at kAudioMeterPeakReleaseDbPerSecond; the mean square is a
/// one-pole average whose time constant is kAudioMeterRmsWindowSeconds. A non-positive or
/// non-finite `deltaSeconds` means "no time passed": the block is still accounted for (a caller
/// that renders offline should see its level), but nothing is released or smoothed over time.
[[nodiscard]] inline AudioMeterReading IntegrateAudioMeter(const AudioMeterReading previous,
                                                                const float blockPeak,
                                                                const float blockMeanSquare,
                                                                const float deltaSeconds) noexcept {
    const auto sanitize = [](const float value) { return (std::isfinite(value) && value > 0.0F) ? value : 0.0F; };
    const float heldPeak = sanitize(previous.peak);
    const float heldMeanSquare = sanitize(previous.rms * previous.rms);
    const float incomingPeak = sanitize(blockPeak);
    const float incomingMeanSquare = sanitize(blockMeanSquare);

    AudioMeterReading reading;
    if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0F) {
        reading.peak = std::max(heldPeak, incomingPeak);
        reading.rms = std::sqrt(std::max(heldMeanSquare, incomingMeanSquare));
        return reading;
    }

    // Release in dB, not in amplitude: 20 dB/s is a constant visual slope on a dBFS meter. Reaching
    // the floor means exactly zero rather than the floor's own amplitude, so "silent" is a value a
    // caller can compare against instead of an inaudible epsilon it has to know about.
    const float heldDb = LinearAudioLevelToDecibels(heldPeak);
    const float releasedDb = std::max(heldDb - kAudioMeterPeakReleaseDbPerSecond * deltaSeconds,
                                      kAudioMeterFloorDb);
    const float releasedPeak =
        releasedDb <= kAudioMeterFloorDb ? 0.0F : DecibelsToLinearAudioLevel(releasedDb);
    reading.peak = std::max(releasedPeak, incomingPeak);

    const float alpha = 1.0F - std::exp(-deltaSeconds / kAudioMeterRmsWindowSeconds);
    const float smoothedMeanSquare = heldMeanSquare + (incomingMeanSquare - heldMeanSquare) * alpha;
    reading.rms = std::sqrt(std::max(smoothedMeanSquare, 0.0F));
    return reading;
}

/// Power-sums two readings. Used when a bus's level is assembled from the voices routed through it:
/// the signals are uncorrelated in practice, so their powers add even though their samples do not.
[[nodiscard]] inline AudioMeterReading CombineAudioMeterReadings(const AudioMeterReading& first,
                                                                      const AudioMeterReading& second) noexcept {
    const auto power = [](const float value) { return (std::isfinite(value) && value > 0.0F) ? value * value : 0.0F; };
    AudioMeterReading combined;
    combined.peak = std::sqrt(power(first.peak) + power(second.peak));
    combined.rms = std::sqrt(power(first.rms) + power(second.rms));
    return combined;
}

/// True when a reading is at or past full scale, i.e. what a mixer should flag. Checked on the peak
/// rather than the average: clipping is a property of the loudest sample, not of the block's energy.
[[nodiscard]] inline bool IsAudioMeterClipping(const AudioMeterReading& reading) noexcept {
    return std::isfinite(reading.peak) && reading.peak > 1.0F;
}

} // namespace AE::Audio
