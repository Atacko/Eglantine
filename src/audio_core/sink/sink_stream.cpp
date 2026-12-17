// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <memory>
#include <span>
#include <vector>

#include "audio_core/audio_core.h"
#include "audio_core/common/common.h"
#include "audio_core/sink/sink_stream.h"
#include "common/common_types.h"
#include "common/fixed_point.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"

namespace AudioCore::Sink {

void SinkStream::AppendBuffer(SinkBuffer& buffer, std::span<s16> samples) {
    if (type == StreamType::In)
        return;

    constexpr s32 min = (std::numeric_limits<s16>::min)();
    constexpr s32 max = (std::numeric_limits<s16>::max)();

    auto yuzu_volume = Settings::Volume();
    if (yuzu_volume > 1.0f)
        yuzu_volume = 0.6f + 20.0f * std::log10(yuzu_volume);
    auto const volume = GetSystemVolume() * GetDeviceVolume() * yuzu_volume;
    output_muted.store(yuzu_volume == 0.0f, std::memory_order_relaxed);
    if (static const bool meter = std::getenv("EDEN_NX2_AUDIO_LEVEL") != nullptr; meter) {
        s32 peak = 0;
        for (const s16 v : samples) {
            peak = std::max<s32>(peak, std::abs(static_cast<s32>(v)));
        }
        s32 prev = level_guest_peak.load(std::memory_order_relaxed);
        while (peak > prev && !level_guest_peak.compare_exchange_weak(prev, peak)) {
        }
    }

    if (system_channels > device_channels) {
        static constexpr std::array<f32, 4> tcoeff{1.0f, 0.596f, 0.354f, 0.707f};
        for (u32 r_offs = 0, w_offs = 0; r_offs < samples.size(); r_offs += system_channels, w_offs += device_channels) {
            std::array<f32, 6> ccoeff{0.f};
            for (u32 i = 0; i < system_channels; ++i)
                ccoeff[i] = f32(samples[r_offs + i]);

            std::array<f32, 6> rcoeff{
                ccoeff[u32(Channels::FrontLeft)],
                ccoeff[u32(Channels::BackLeft)],
                ccoeff[u32(Channels::Center)],
                ccoeff[u32(Channels::LFE)],
                ccoeff[u32(Channels::BackRight)],
                ccoeff[u32(Channels::FrontRight)],
            };

            const f32 left  = rcoeff[0] * tcoeff[0] + rcoeff[2] * tcoeff[1] + rcoeff[3] * tcoeff[2] + rcoeff[1] * tcoeff[3];
            const f32 right = rcoeff[5] * tcoeff[0] + rcoeff[2] * tcoeff[1] + rcoeff[3] * tcoeff[2] + rcoeff[4] * tcoeff[3];

            samples[w_offs + 0] = s16(std::clamp(s32(left * volume),  min, max));
            samples[w_offs + 1] = s16(std::clamp(s32(right * volume), min, max));
        }

        QueueOutput(buffer, samples.first(samples.size() / system_channels * device_channels));
    } else if (system_channels < device_channels) {
        std::vector<s16> new_samples(samples.size() / system_channels * device_channels);
        for (u32 r_offs = 0, w_offs = 0; r_offs < samples.size(); r_offs += system_channels, w_offs += device_channels)
            for (u32 channel = 0; channel < system_channels; ++channel)
                new_samples[w_offs + channel] = s16(std::clamp(s32(f32(samples[r_offs + channel]) * volume), min, max));

        QueueOutput(buffer, new_samples);
    } else {
        if (volume != 1.0f) {
            for (u32 i = 0; i < samples.size(); ++i)
                samples[i] = s16(std::clamp(s32(f32(samples[i]) * volume), min, max));
        }

        QueueOutput(buffer, samples);
    }
}

void SinkStream::QueueOutput(SinkBuffer buffer, std::span<const s16> samples) {
    if (buffer.frames == 0) {
        return;
    }

    std::unique_lock lk{release_mutex};
    release_cv.wait(lk, [this] {
        return queued_buffers < BufferQueueCapacity || IsPaused() || system.IsShuttingDown();
    });
    if (queued_buffers == BufferQueueCapacity || system.IsShuttingDown()) {
        return;
    }

    // The callback takes the same lock, so it sees the descriptor, PCM, and queue count together.
    const auto free_frames = (SampleBufferCapacity - samples_buffer.Size()) / device_channels;
    buffer.frames_stored = static_cast<u32>((std::min)(
        {buffer.frames, static_cast<u64>(free_frames),
         static_cast<u64>(samples.size() / device_channels)}));
    if (!queue.TryEmplace(buffer)) {
        return;
    }
    if (buffer.frames_stored != 0) {
        samples_buffer.Push(samples.first(buffer.frames_stored * device_channels));
    }
    ++queued_buffers;
}

std::vector<s16> SinkStream::PopSamples(u64 num_samples) {
    if (type != StreamType::In) {
        return std::vector<s16>(num_samples);
    }
    auto samples{samples_buffer.Pop(num_samples)};

    if (samples.size() < num_samples)
        samples.resize(num_samples, 0);
    return samples;
}

std::vector<s16> SinkStream::ReleaseBuffer(u64 num_samples) {
    auto samples{PopSamples(num_samples)};

    // TODO: Up-mix to 6 channels if the game expects it.
    // For audio input this is unlikely to ever be the case though.

    // Incoming mic volume seems to always be very quiet, so multiply by an additional 8 here.
    // TODO: Play with this and find something that works better.
    constexpr s32 min = (std::numeric_limits<s16>::min)();
    constexpr s32 max = (std::numeric_limits<s16>::max)();
    auto volume{GetSystemVolume() * GetDeviceVolume() * 8};
    for (u32 i = 0; i < samples.size(); i++)
        samples[i] = s16(std::clamp(s32(f32(samples[i]) * volume), min, max));

    return samples;
}

void SinkStream::ClearQueue() {
    {
        std::scoped_lock lk{release_mutex};

        reset_output_history.store(true, std::memory_order_relaxed);
        samples_buffer.Pop();
        SinkBuffer tmp;
        while (queue.TryPop(tmp));

        queued_buffers = 0;
        playing_buffer = {};
        playing_buffer.consumed = true;
    }
    release_cv.notify_all();
}

void SinkStream::ProcessAudioIn(std::span<const s16> input_buffer, std::size_t num_frames) {
    const std::size_t num_channels = GetDeviceChannels();
    const std::size_t frame_size = num_channels;
    size_t frames_written{0};

    // If we're paused or going to shut down, we don't want to consume buffers as coretiming is
    // paused and we'll desync, so just return.
    if (system.IsPaused() || system.IsShuttingDown())
        return;

    while (frames_written < num_frames) {
        // If the playing buffer has been consumed or has no frames, we need a new one
        if (playing_buffer.consumed || playing_buffer.frames == 0) {
            if (!queue.TryPop(playing_buffer)) {
                // If no buffer was available we've underrun, just push the samples and
                // continue.
                samples_buffer.Push(&input_buffer[frames_written * frame_size], (num_frames - frames_written) * frame_size);
                frames_written = num_frames;
                continue;
            }
            // Successfully dequeued a new buffer.
            queued_buffers--;
        }

        // Get the minimum frames available between the currently playing buffer, and the
        // amount we have left to fill
        size_t frames_available{std::min<u64>(playing_buffer.frames - playing_buffer.frames_played, num_frames - frames_written)};

        samples_buffer.Push(&input_buffer[frames_written * frame_size], frames_available * frame_size);

        frames_written += frames_available;
        playing_buffer.frames_played += frames_available;

        // If that's all the frames in the current buffer, add its samples and mark it as
        // consumed
        if (playing_buffer.frames_played >= playing_buffer.frames)
            playing_buffer.consumed = true;
    }

    // EDEN_NX2_AUDIO_IN_LEVEL: log the captured peak about every two seconds (is the mic heard?).
    if (static const bool meter = std::getenv("EDEN_NX2_AUDIO_IN_LEVEL") != nullptr; meter) {
        for (size_t i = 0; i < frames_written * frame_size; ++i) {
            level_peak = std::max<s32>(level_peak, std::abs(static_cast<s32>(input_buffer[i])));
        }
        level_frames += frames_written;
        if (level_frames >= TargetSampleRate * 2) {
            LOG_INFO(Audio, "Audio input peak over {} frames: {} of 32767", level_frames,
                     level_peak);
            level_frames = 0;
            level_peak = 0;
        }
    }

    // update sample counts fuer audio-ins
    {
        std::scoped_lock lk{sample_count_lock};
        last_sample_count_update_time = system.CoreTiming().GetGlobalTimeNs();
        min_played_sample_count = max_played_sample_count;
        max_played_sample_count += frames_written;
    }
}

void SinkStream::ProcessAudioOutAndRender(std::span<s16> output_buffer, std::size_t num_frames) {
    if (num_frames == 0) {
        return;
    }

    const std::size_t channels = GetDeviceChannels();
    output_buffer = output_buffer.first(num_frames * channels);
    std::size_t guest_frames_elapsed{};

    const bool shutting_down = system.IsShuttingDown();
    if (IsPaused() || system.IsPaused() || shutting_down) {
        output_underrun.Reset();
        std::ranges::fill(output_buffer, s16{0});
        if (shutting_down) {
            {
                std::scoped_lock lock{release_mutex};
                queued_buffers.store(0);
            }
            release_cv.notify_all();
        }
        return;
    }

    const bool muted = output_muted.load(std::memory_order_relaxed) ||
                       GetSystemVolume() == 0.0f || GetDeviceVolume() == 0.0f;
    if (reset_output_history.exchange(false, std::memory_order_relaxed) || muted) {
        output_underrun.Reset();
    }

    while (guest_frames_elapsed < num_frames) {
        std::size_t available{};
        std::size_t ready{};
        bool dequeued{};
        auto target = output_buffer.subspan(guest_frames_elapsed * channels);
        {
            std::scoped_lock lock{release_mutex};
            if (playing_buffer.consumed || playing_buffer.frames == 0) {
                if (!queue.TryPop(playing_buffer)) {
                    break;
                }
                --queued_buffers;
                dequeued = true;
            }

            available = (std::min<u64>)(
                playing_buffer.frames - playing_buffer.frames_played,
                num_frames - guest_frames_elapsed);
            if (playing_buffer.frames_played < playing_buffer.frames_stored) {
                const auto remaining = playing_buffer.frames_stored - playing_buffer.frames_played;
                const auto samples = (std::min<u64>)(available, remaining) * channels;
                ready = samples_buffer.Pop(target.data(), samples) / channels;
            }
            playing_buffer.frames_played += available;
            playing_buffer.consumed = playing_buffer.frames_played == playing_buffer.frames;
        }
        if (dequeued) {
            release_cv.notify_all();
        }

        if (ready != 0 && !muted) {
            output_underrun.Play(target.first(ready * channels), channels);
        }
        if (ready < available && !muted) {
            output_underrun.Fill(target.subspan(ready * channels, (available - ready) * channels),
                                 channels);
        }

        // A truncated descriptor still occupies its guest playback time. An empty queue does not.
        guest_frames_elapsed += available;
    }

    if (muted) {
        std::ranges::fill(output_buffer, s16{0});
    } else if (guest_frames_elapsed < num_frames) {
        output_underrun.Fill(output_buffer.subspan(guest_frames_elapsed * channels), channels);
    }

    // EDEN_NX2_AUDIO_LEVEL: log the output peak about every two seconds (is a game audible?).
    if (static const bool meter = std::getenv("EDEN_NX2_AUDIO_LEVEL") != nullptr; meter) {
        for (size_t i = 0; i < num_frames * channels; ++i) {
            level_peak = std::max<s32>(level_peak, std::abs(static_cast<s32>(output_buffer[i])));
        }
        level_frames += num_frames;
        if (level_frames >= TargetSampleRate * 2) {
            LOG_INFO(Audio,
                     "Audio output peak over {} frames: {} of 32767 (guest {}, system volume {}, "
                     "device volume {}, played {})",
                     level_frames, level_peak, level_guest_peak.exchange(0), GetSystemVolume(),
                     GetDeviceVolume(), max_played_sample_count);
            level_frames = 0;
            level_peak = 0;
        }
    }

    {
        std::scoped_lock lk{sample_count_lock};
        last_sample_count_update_time = system.CoreTiming().GetGlobalTimeNs();
        min_played_sample_count = max_played_sample_count;
        max_played_sample_count += guest_frames_elapsed;
    }
}

u64 SinkStream::GetPlayedSampleCountForSaveState() {
    std::scoped_lock lk{sample_count_lock};
    return max_played_sample_count;
}

void SinkStream::SetPlayedSampleCountForSaveState(u64 count) {
    std::scoped_lock lk{sample_count_lock};
    last_sample_count_update_time = system.CoreTiming().GetGlobalTimeNs();
    min_played_sample_count = count;
    max_played_sample_count = count;
}

u64 SinkStream::GetExpectedPlayedSampleCount() {
    std::scoped_lock lk{sample_count_lock};
    auto cur_time{system.CoreTiming().GetGlobalTimeNs()};
    auto time_delta{
        (std::max)(cur_time - last_sample_count_update_time, std::chrono::nanoseconds{0})};
    auto exp_played_sample_count{min_played_sample_count + (TargetSampleRate * time_delta) / std::chrono::seconds{1}};

    // Add 25ms of latency in sample reporting to allow for some leeway in scheduler timings
    return std::min<u64>(exp_played_sample_count, max_played_sample_count) + TargetSampleCount * 5;
}

void SinkStream::WaitFreeSpace(std::stop_token stop_token) {
    std::unique_lock lk{release_mutex};

    auto can_continue = [this]() {
        return paused || queued_buffers < max_queue_size;
    };

    release_cv.wait_for(lk, std::chrono::milliseconds(7), can_continue);

    if (queued_buffers > max_queue_size + 3) {
        release_cv.wait(lk, stop_token, can_continue);
    }
}

void SinkStream::SignalPause() {
    {
        std::scoped_lock lk{release_mutex};
        paused = true;
        reset_output_history.store(true, std::memory_order_relaxed);
    }
    release_cv.notify_all();
}

void SinkStream::StopSilentDevice() {
    if (silent_device.joinable()) {
        silent_device.request_stop();
        silent_device.join();
    }
}

void SinkStream::StartSilentDevice() {
    silent_device = std::jthread([this](std::stop_token stop_token) {
        Common::SetCurrentThreadName("SilentAudioDevice");
        std::vector<s16> samples(TargetSampleCount * device_channels);
        constexpr auto period = std::chrono::nanoseconds{std::chrono::seconds{1}} * TargetSampleCount / TargetSampleRate;
        auto next = std::chrono::steady_clock::now();
        while (!stop_token.stop_requested()) {
            // No burst to catch up after a stall, a real device would not do that either.
            next = (std::max)(next + period, std::chrono::steady_clock::now());
            std::this_thread::sleep_until(next);
            if (paused)
                continue;
            if (type == StreamType::In) {
                std::fill(samples.begin(), samples.end(), s16{0});
                ProcessAudioIn(samples, TargetSampleCount);
            } else {
                ProcessAudioOutAndRender(samples, TargetSampleCount);
            }
        }
    });
}

} // namespace AudioCore::Sink
