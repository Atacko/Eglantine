// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

#include "audio_core/common/common.h"
#include "audio_core/sink/output_underrun.h"
#include "common/bounded_threadsafe_queue.h"
#include "common/common_types.h"
#include "common/polyfill_thread.h"
#include "common/ring_buffer.h"
#include "common/thread.h"

namespace Core {
class System;
}

namespace AudioCore::Sink {

enum class StreamType {
    Render,
    Out,
    In,
};

struct SinkBuffer {
    u64 frames;
    u64 frames_played;
    u64 tag;
    bool consumed;
    u32 frames_stored{};
};

class SinkStream {
public:
    explicit SinkStream(Core::System& system_, StreamType type_) : system{system_}, type{type_} {}
    virtual ~SinkStream() {}

    virtual void Finalize() {}

    virtual void Start(bool resume = false) {}

    virtual void Stop() {}

    bool IsPaused() const {
        return paused;
    }

    u32 GetSystemChannels() const {
        return system_channels;
    }

    void SetSystemChannels(u32 channels) {
        system_channels = channels;
    }

    u32 GetDeviceChannels() const {
        return device_channels;
    }

    f32 GetSystemVolume() const {
        return system_volume.load(std::memory_order_relaxed);
    }

    f32 GetDeviceVolume() const {
        return device_volume.load(std::memory_order_relaxed);
    }

    void SetSystemVolume(f32 volume_) {
        system_volume.store(volume_, std::memory_order_relaxed);
    }

    void SetDeviceVolume(f32 volume_) {
        device_volume.store(volume_, std::memory_order_relaxed);
    }

    u32 GetQueueSize() const {
        return queued_buffers.load();
    }

    void SetRingSize(u32 ring_size) {
        max_queue_size = ring_size;
    }

    virtual void AppendBuffer(SinkBuffer& buffer, std::span<s16> samples);

    virtual std::vector<s16> ReleaseBuffer(u64 num_samples);

    std::vector<s16> PopSamples(u64 num_samples);

    void ClearQueue();

    void ProcessAudioIn(std::span<const s16> input_buffer, std::size_t num_frames);

    void ProcessAudioOutAndRender(std::span<s16> output_buffer, std::size_t num_frames);

    u64 GetExpectedPlayedSampleCount();

    u64 GetPlayedSampleCountForSaveState();
    void SetPlayedSampleCountForSaveState(u64 count);

    void WaitFreeSpace(std::stop_token stop_token);

protected:
    void SignalPause();

    void StartSilentDevice();
    void StopSilentDevice();

    Core::System& system;
    StreamType type;
    u32 system_channels{2};
    u32 device_channels{2};
    std::atomic<bool> paused{true};
    std::string name{};

private:
    static constexpr u32 BufferQueueCapacity = 0x10000;
    static constexpr std::size_t SampleBufferCapacity = 0x10000;

    void QueueOutput(SinkBuffer buffer, std::span<const s16> samples);

    Common::RingBuffer<s16, SampleBufferCapacity> samples_buffer;
    Common::SPSCQueue<SinkBuffer, BufferQueueCapacity> queue;
    SinkBuffer playing_buffer{};
    OutputUnderrun output_underrun;
    std::atomic<bool> reset_output_history{};
    std::atomic<bool> output_muted{};
    s32 level_peak{};
    std::atomic<s32> level_guest_peak{};
    u64 level_frames{};
    std::atomic<u32> queued_buffers{};
    u32 max_queue_size{};
    std::mutex sample_count_lock;
    u64 min_played_sample_count{};
    u64 max_played_sample_count{};
    std::chrono::nanoseconds last_sample_count_update_time{};
    std::atomic<f32> system_volume{1.0f};
    std::atomic<f32> device_volume{1.0f};
    std::condition_variable_any release_cv;
    std::mutex release_mutex;
    std::jthread silent_device;
};

using SinkStreamPtr = std::unique_ptr<SinkStream>;

}
