// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <limits>
#include "audio_core/audio_core.h"
#include "audio_core/audio_manager.h"
#include "audio_core/device/audio_buffer.h"
#include "audio_core/device/device_session.h"
#include "audio_core/sink/sink_stream.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/det_mode.h"
#include "core/guest_memory.h"
#include "core/memory.h"

#include "core/hle/kernel/k_process.h"

namespace AudioCore {

using namespace std::literals;
constexpr auto INCREMENT_TIME{5ms};

DeviceSession::DeviceSession(Core::System& system_)
    : system{system_}, thread_event{Core::Timing::CreateEvent(
                           "AudioOutSampleTick",
                           [this](s64 time, std::chrono::nanoseconds) { return ThreadFunc(); })} {}

DeviceSession::~DeviceSession() {
    Finalize();
}

Result DeviceSession::Initialize(std::string_view name_, SampleFormat sample_format_,
                                 u16 channel_count_, size_t session_id_, Kernel::KProcess* handle_,
                                 u64 applet_resource_user_id_, Sink::StreamType type_) {
    if (stream) {
        Finalize();
    }
    name = fmt::format("{}-{}", name_, session_id_);
    type = type_;
    sample_format = sample_format_;
    channel_count = channel_count_;
    session_id = session_id_;
    handle = handle_;
    handle->Open(system.Kernel());
    applet_resource_user_id = applet_resource_user_id_;

    if (type == Sink::StreamType::In) {
        sink = &system.AudioCore().GetInputSink();
    } else {
        sink = &system.AudioCore().GetOutputSink();
    }
    stream = sink->AcquireSinkStream(system, channel_count, name, type);
    initialized = true;
    return ResultSuccess;
}

void DeviceSession::Finalize() {
    if (initialized) {
        Stop();
        sink->CloseStream(stream);
        stream = nullptr;
    }

    if (handle) {
        handle->Close(system.Kernel());
        handle = nullptr;
    }
}

void DeviceSession::Start() {
    if (stream) {
        stream->Start();
        if (Core::Det::g_mode_requested) {
            det_last_ns = system.CoreTiming().HostSafeNow().count();
            det_frame_remainder = 0;
        }
        system.CoreTiming().ScheduleLoopingEvent(std::chrono::nanoseconds::zero(), INCREMENT_TIME,
                                                 thread_event);
    }
}

void DeviceSession::Stop() {
    if (stream) {
        stream->Stop();
        system.CoreTiming().UnscheduleEvent(thread_event, {});
    }
}

void DeviceSession::ClearBuffers() {
    if (stream) {
        stream->ClearQueue();
        if (Core::Det::g_mode_requested) {
            det_played.store(det_appended.load());
        }
    }
}

void DeviceSession::AppendBuffers(std::span<const AudioBuffer> buffers) {
    for (const auto& buffer : buffers) {
        Sink::SinkBuffer new_buffer{
            .frames = buffer.size / (channel_count * sizeof(s16)),
            .frames_played = 0,
            .tag = buffer.tag,
            .consumed = false,
        };
        if (Core::Det::g_mode_requested) {
            det_appended += new_buffer.frames;
        }

        tmp_samples.resize_destructive(buffer.size / sizeof(s16));
        if (type == Sink::StreamType::In) {
            stream->AppendBuffer(new_buffer, tmp_samples);
        } else {
            Core::Memory::CpuGuestMemory<s16, Core::Memory::GuestMemoryFlags::UnsafeRead> samples(
                handle->GetMemory(), buffer.samples, buffer.size / sizeof(s16));
            stream->AppendBuffer(new_buffer, samples);
        }
    }
}

void DeviceSession::ReleaseBuffer(const AudioBuffer& buffer) const {
    if (type == Sink::StreamType::In) {
        auto samples{stream->ReleaseBuffer(buffer.size / sizeof(s16))};
        if (Core::Det::ModeActive()) {
            std::fill(samples.begin(), samples.end(), s16{0});
        }
        handle->GetMemory().WriteBlockUnsafe(buffer.samples, samples.data(), buffer.size);
    }
}

bool DeviceSession::IsBufferConsumed(const AudioBuffer& buffer) const {
    return played_sample_count >= buffer.end_timestamp;
}

void DeviceSession::SetVolume(f32 volume) const {
    if (stream) {
        stream->SetSystemVolume(volume);
    }
}

u64 DeviceSession::GetStreamPlayedSampleCountForSaveState() const {
    if (Core::Det::ModeActive()) {
        return det_played.load();
    }
    return stream ? stream->GetPlayedSampleCountForSaveState() : 0;
}

void DeviceSession::SetPlayedSampleCountForSaveState(u64 count) {
    if (stream) {
        stream->SetPlayedSampleCountForSaveState(count);
    }
    if (Core::Det::g_mode_requested) {
        det_played.store(count);
        det_appended.store(count);
        det_last_ns = std::numeric_limits<s64>::max();
        det_frame_remainder = 0;
    }
    played_sample_count = Core::Det::ModeActive() && type == Sink::StreamType::Out
                              ? count + 240 * 5
                              : count;
}

u64 DeviceSession::GetPlayedSampleCount() const {
    return played_sample_count;
}

void DeviceSession::SkipUnregisteredFrames(u64 frames) {
    if (Core::Det::g_mode_requested && frames != 0) {
        det_appended += frames;
    }
}

std::optional<std::chrono::nanoseconds> DeviceSession::ThreadFunc() {
    const auto manager = type == Sink::StreamType::Out ? Event::Type::AudioOutManager
                                                       : Event::Type::AudioInManager;
    if (Core::Det::ModeActive()) {
        const s64 now = system.CoreTiming().GetGlobalTimeNs().count();
        const s64 elapsed = (std::max)(now - det_last_ns, s64{0});
        det_last_ns = now;
        const u64 scaled = static_cast<u64>(elapsed) * 48000 + det_frame_remainder;
        const u64 advance = scaled / 1'000'000'000;
        det_frame_remainder = scaled % 1'000'000'000;
        u64 played = det_played.load();
        u64 next = 0;
        do {
            next = (std::min)(played + advance, det_appended.load());
        } while (!det_played.compare_exchange_weak(played, next));
        played_sample_count = type == Sink::StreamType::Out ? next + 240 * 5 : next;
        Core::Det::DeferToCpuThread([&system = system, manager] {
            system.AudioCore().GetAudioManager().RunManagerNow(manager);
        });
        return std::nullopt;
    }
    if (!stream) {
        return std::nullopt;
    }
    played_sample_count = stream->GetExpectedPlayedSampleCount();
    system.AudioCore().GetAudioManager().SetEvent(manager, true);
    return std::nullopt;
}

void DeviceSession::SetRingSize(u32 ring_size) {
    stream->SetRingSize(ring_size);
}

}
