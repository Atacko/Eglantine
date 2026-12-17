// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <mutex>

#include "audio_core/audio_core.h"
#include "audio_core/audio_event.h"
#include "audio_core/audio_manager.h"
#include "audio_core/out/audio_out_system.h"
#include "common/logging.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/hle/kernel/k_event.h"
#include "core/hle/kernel/k_readable_event.h"
#include "core/hle/kernel/k_scheduler.h"

// See texture_cache/util.h
template<typename T, size_t N>
#if BOOST_VERSION >= 108100 || __GNUC__ > 12
[[nodiscard]] boost::container::static_vector<T, N> FixStaticVectorADL(const boost::container::static_vector<T, N>& v) {
    return v;
}
#else
[[nodiscard]] std::vector<T> FixStaticVectorADL(const boost::container::static_vector<T, N>& v) {
    std::vector<T> u;
    for (auto const& e : v)
        u.push_back(e);
    return u;
}
#endif

namespace AudioCore::AudioOut {

System::System(Core::System& system_, Kernel::KEvent* event_, size_t session_id_)
    : system{system_}, buffer_event{event_},
      session_id{session_id_}, session{std::make_unique<DeviceSession>(system_)} {}

System::~System() {
    Finalize();
}

void System::Finalize() {
    Stop();
    session->Finalize();
}

std::string_view System::GetDefaultOutputDeviceName() const {
    return "DeviceOut";
}

Result System::IsConfigValid(std::string_view device_name,
                             const AudioOutParameter& in_params) const {
    if ((device_name.size() > 0) && (device_name != GetDefaultOutputDeviceName())) {
        return Service::Audio::ResultNotFound;
    }

    if (in_params.sample_rate != TargetSampleRate && in_params.sample_rate > 0) {
        return Service::Audio::ResultInvalidSampleRate;
    }

    if (in_params.channel_count == 0 || in_params.channel_count == 2 ||
        in_params.channel_count == 6) {
        return ResultSuccess;
    }

    return Service::Audio::ResultInvalidChannelCount;
}

Result System::Initialize(std::string device_name, const AudioOutParameter& in_params,
                          Kernel::KProcess* handle_, u64 applet_resource_user_id_) {
    auto result = IsConfigValid(device_name, in_params);
    if (result.IsError()) {
        return result;
    }

    handle = handle_;
    applet_resource_user_id = applet_resource_user_id_;
    if (device_name.empty() || device_name[0] == '\0') {
        name = std::string(GetDefaultOutputDeviceName());
    } else {
        name = std::move(device_name);
    }

    sample_rate = TargetSampleRate;
    sample_format = SampleFormat::PcmInt16;
    channel_count = in_params.channel_count <= 2 ? 2 : 6;
    volume = 1.0f;
    return ResultSuccess;
}

void System::StartSession() {
    session->Start();
}

size_t System::GetSessionId() const {
    return session_id;
}

Result System::Start() {
    if (state != State::Stopped) {
        return Service::Audio::ResultOperationFailed;
    }

    session->Initialize(name, sample_format, channel_count, session_id, handle,
                        applet_resource_user_id, Sink::StreamType::Out);
    session->SetVolume(volume);
    session->Start();
    state = State::Started;

    boost::container::static_vector<AudioBuffer, BufferCount> buffers_to_flush{};
    buffers.RegisterBuffers(buffers_to_flush);
    session->AppendBuffers(FixStaticVectorADL(buffers_to_flush));
    session->SetRingSize(static_cast<u32>(buffers_to_flush.size()));

    return ResultSuccess;
}

void System::CaptureSaveState(Common::SaveState::Archive& ar) {
    u8 started = state == State::Started ? 1 : 0;
    ar.Do(started);
    ar.Do(volume);
    buffers.DoSaveState(ar);
    // The buffers' timestamps count samples from the device's start: the restored device has to
    // continue from the same total, or nothing it plays releases them.
    u64 played = started != 0 ? session->GetStreamPlayedSampleCountForSaveState()
                              : session->GetPlayedSampleCount();
    ar.Do(played);
    // v3: the output device volume lives in the sink (set through an IAudioDevice the game may
    // have closed since), so it travels with the audio out.
    f32 device_volume = system.AudioCore().GetOutputSink().GetDeviceVolume();
    ar.Do(device_volume);
    // v4: buffer_event signal state (SVCI skips same-boot loads, and stopped sessions don't tick).
    u8 event_signaled = 0;
    {
        Kernel::KScopedSchedulerLock lk{system.Kernel()};
        event_signaled = buffer_event->GetReadableEvent().IsSignaled(system.Kernel()) ? 1 : 0;
    }
    ar.Do(event_signaled);
    LOG_INFO(Service_Audio,
             "Save state: audio out {} saved: started {}, volume {}, device volume {}, played {}, "
             "event {}, {} buffers",
             name, started, volume, device_volume, played, event_signaled,
             buffers.GetTotalBufferCount());
}

void System::ResetForSaveState() {
    if (state == State::Started) {
        session->Stop();
        session->ClearBuffers();
        state = State::Stopped;
    }
}

bool System::ValidateSaveState(Common::SaveState::Archive& ar, u32 version,
                               std::string& error) const {
    u8 started = 0;
    f32 saved_volume = 1.0f;
    ar.Do(started);
    ar.Do(saved_volume);
    if (!buffers.ValidateSaveState(ar)) {
        error = ar.Error();
        return false;
    }
    u64 played = 0;
    ar.Do(played);
    f32 device_volume = -1.0f;
    if (version >= 3) {
        ar.Do(device_volume);
    }
    u8 event_signaled = 0;
    if (version >= 4) {
        ar.Do(event_signaled);
    }
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (ar.Remaining() != 0) {
        error = "audio out data has trailing bytes";
        return false;
    }
    return true;
}

bool System::RestoreSaveState(Common::SaveState::Archive& ar, u32 version, std::string& error) {
    if (state != State::Stopped) {
        error = "the audio out session is already started";
        return false;
    }
    u8 started = 0;
    f32 saved_volume = 1.0f;
    ar.Do(started);
    ar.Do(saved_volume);
    buffers.DoSaveState(ar);
    u64 played = 0;
    ar.Do(played);
    f32 device_volume = -1.0f;
    if (version >= 3) {
        ar.Do(device_volume);
    }
    u8 event_signaled = 0;
    if (version >= 4) {
        ar.Do(event_signaled);
    }
    if (!ar.Ok()) {
        error = ar.Error();
        return false;
    }
    if (ar.Remaining() != 0) {
        error = "audio out data has trailing bytes";
        return false;
    }
    if (device_volume >= 0.0f) {
        system.AudioCore().GetOutputSink().SetDeviceVolume(device_volume);
        LOG_INFO(Service_Audio, "Save state: output device volume {} restored", device_volume);
    }
    volume = saved_volume;
    if (started != 0) {
        session->Initialize(name, sample_format, channel_count, session_id, handle,
                            applet_resource_user_id, Sink::StreamType::Out);
        session->SetVolume(volume);
        session->Start();
        session->SetPlayedSampleCountForSaveState(played);
        state = State::Started;
        boost::container::static_vector<AudioBuffer, BufferCount> registered{};
        buffers.GetRegisteredBuffers(registered);
        boost::container::static_vector<AudioBuffer, BufferCount> to_queue{};
        const u64 frame_bytes = static_cast<u64>(channel_count) * sizeof(s16);
        for (auto b : registered) {
            if (played >= b.end_timestamp) {
                continue;
            }
            if (played > b.start_timestamp) {
                if (frame_bytes == 0) {
                    continue;
                }
                const u64 total_frames = b.size / frame_bytes;
                const u64 consumed_frames = played - b.start_timestamp;
                if (consumed_frames >= total_frames) {
                    continue;
                }
                const u64 consumed_bytes = consumed_frames * frame_bytes;
                b.samples += consumed_bytes;
                b.size -= consumed_bytes;
            }
            to_queue.push_back(b);
        }
        session->AppendBuffers(FixStaticVectorADL(to_queue));
        session->SetRingSize(static_cast<u32>(to_queue.size()));
        for (const auto& b : to_queue) {
            LOG_INFO(Service_Audio,
                     "Save state: audio out buffer tag {:#x} samples {:#x} size {:#x} timestamps "
                     "{}..{}",
                     b.tag, b.samples, b.size, b.start_timestamp, b.end_timestamp);
        }
    } else {
        session->SetPlayedSampleCountForSaveState(played);
    }
    if (version >= 4) {
        if (event_signaled != 0) {
            buffer_event->Signal(system.Kernel());
        } else {
            buffer_event->Clear(system.Kernel());
        }
    }
    LOG_INFO(Service_Audio,
             "Save state: audio out {} restored: started {}, volume {}, played {}, {} buffers",
             name, started, volume, played, buffers.GetTotalBufferCount());
    return true;
}

Result System::Stop() {
    if (state == State::Started) {
        session->Stop();
        session->SetVolume(0.0f);
        session->ClearBuffers();
        if (buffers.ReleaseBuffers(system.CoreTiming(), *session, true)) {
            buffer_event->Signal(system.Kernel());
        }
        state = State::Stopped;
    }

    return ResultSuccess;
}

bool System::AppendBuffer(const AudioOutBuffer& buffer, u64 tag) {
    if (buffers.GetTotalBufferCount() == BufferCount) {
        return false;
    }

    const auto timestamp{buffers.GetNextTimestamp()};
    const AudioBuffer new_buffer{
        .start_timestamp = timestamp,
        .end_timestamp = timestamp + buffer.size / (channel_count * sizeof(s16)),
        .played_timestamp = 0,
        .samples = buffer.samples,
        .tag = tag,
        .size = buffer.size,
    };

    buffers.AppendBuffer(new_buffer);
    RegisterBuffers();

    return true;
}

void System::RegisterBuffers() {
    if (state == State::Started) {
        boost::container::static_vector<AudioBuffer, BufferCount> registered_buffers{};
        buffers.RegisterBuffers(registered_buffers);
        session->AppendBuffers(FixStaticVectorADL(registered_buffers));
    }
}

void System::ReleaseBuffers() {
    bool signal{buffers.ReleaseBuffers(system.CoreTiming(), *session, false)};
    if (signal) {
        // Signal if any buffer was released, or if none are registered, we need more.
        buffer_event->Signal(system.Kernel());
    }
}

u32 System::GetReleasedBuffers(std::span<u64> tags) {
    return buffers.GetReleasedBuffers(tags);
}

bool System::FlushAudioOutBuffers() {
    if (state != State::Started) {
        return false;
    }

    u32 buffers_released{};
    buffers.FlushBuffers(buffers_released);

    if (buffers_released > 0) {
        buffer_event->Signal(system.Kernel());
    }
    return true;
}

u16 System::GetChannelCount() const {
    return channel_count;
}

u32 System::GetSampleRate() const {
    return sample_rate;
}

SampleFormat System::GetSampleFormat() const {
    return sample_format;
}

State System::GetState() {
    switch (state) {
    case State::Started:
    case State::Stopped:
        return state;
    default:
        LOG_ERROR(Service_Audio, "AudioOut invalid state!");
        state = State::Stopped;
        break;
    }
    return state;
}

std::string System::GetName() const {
    return name;
}

f32 System::GetVolume() const {
    return volume;
}

void System::SetVolume(const f32 volume_) {
    volume = volume_;
    session->SetVolume(volume_);
}

bool System::ContainsAudioBuffer(const u64 tag) const {
    return buffers.ContainsBuffer(tag);
}

u32 System::GetBufferCount() const {
    return buffers.GetAppendedRegisteredCount();
}

u64 System::GetPlayedSampleCount() const {
    return session->GetPlayedSampleCount();
}

} // namespace AudioCore::AudioOut
