// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

#include "audio_core/common/common.h"

namespace AudioCore::Sink {

class OutputUnderrun {
public:
    void Reset() {
        history_frames = 0;
        history_end = 0;
        missing_frames = 0;
        recovered_frames = RecoveryFrames;
    }

    void Play(std::span<s16> samples, std::size_t channels) {
        if (missing_frames != 0) {
            history_frames = 0;
            history_end = 0;
            missing_frames = 0;
            recovered_frames = 0;
        }
        const std::size_t frames = samples.size() / channels;
        const auto blend_frames = (std::min)(frames, RecoveryFrames - recovered_frames);
        for (std::size_t frame = 0; frame < blend_frames; ++frame) {
            const auto guest_gain = static_cast<s32>(++recovered_frames);
            const auto tail_gain = static_cast<s32>(RecoveryFrames - recovered_frames);
            for (std::size_t channel = 0; channel < channels; ++channel) {
                auto& sample = samples[frame * channels + channel];
                sample = static_cast<s16>((last_concealed[channel] * tail_gain + sample * guest_gain) /
                                          static_cast<s32>(RecoveryFrames));
            }
        }

        const auto tail_frames = (std::min)(frames, HistoryFrames);
        const auto tail = samples.last(tail_frames * channels);
        const auto first_frames = (std::min)(tail_frames, HistoryFrames - history_end);
        std::ranges::copy(tail.first(first_frames * channels),
                          history.data() + history_end * channels);
        std::ranges::copy(tail.subspan(first_frames * channels), history.data());
        history_end = (history_end + tail_frames) % HistoryFrames;
        history_frames = (std::min)(HistoryFrames, history_frames + tail_frames);
    }

    void Fill(std::span<s16> samples, std::size_t channels) {
        if (history_frames == 0) {
            std::ranges::fill(samples, s16{0});
            return;
        }
        const std::size_t frames = samples.size() / channels;
        const auto replay_frames = (std::min)(frames, FadeFrames - missing_frames);
        for (std::size_t frame = 0; frame < replay_frames; ++frame) {
            // Reflect the tail at each end so it starts at the most recent frame and has no seam.
            const auto phase = missing_frames % (2 * history_frames);
            const auto offset = (std::min)(phase, 2 * history_frames - 1 - phase);
            const auto index = (history_end + HistoryFrames - 1 - offset) % HistoryFrames;
            const auto gain = static_cast<s32>(FadeFrames - ++missing_frames);
            for (std::size_t channel = 0; channel < channels; ++channel) {
                const auto sample = static_cast<s16>(history[index * channels + channel] * gain /
                                                     static_cast<s32>(FadeFrames));
                samples[frame * channels + channel] = sample;
                last_concealed[channel] = sample;
            }
        }
        std::ranges::fill(samples.subspan(replay_frames * channels), s16{0});
    }

private:
    static constexpr std::size_t HistoryFrames = TargetSampleCount * 2;
    static constexpr std::size_t FadeFrames = TargetSampleCount * 6;
    static constexpr std::size_t RecoveryFrames = TargetSampleCount / 2;

    std::array<s16, HistoryFrames * MaxChannels> history{};
    std::array<s16, MaxChannels> last_concealed{};
    std::size_t history_frames{};
    std::size_t history_end{};
    std::size_t missing_frames{};
    std::size_t recovered_frames{RecoveryFrames};
};

} // namespace AudioCore::Sink
