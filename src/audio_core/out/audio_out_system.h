// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/savestate/archive.h"

#include <atomic>
#include <memory>
#include <span>
#include <string>

#include "audio_core/common/common.h"
#include "audio_core/device/audio_buffers.h"
#include "audio_core/device/device_session.h"
#include "core/hle/service/audio/errors.h"

namespace Core {
class System;
}

namespace Kernel {
class KEvent;
class KProcess;
}

namespace AudioCore::AudioOut {

constexpr SessionTypes SessionType = SessionTypes::AudioOut;

struct AudioOutParameter {
     s32_le sample_rate;
     u16_le channel_count;
     u16_le reserved;
};
static_assert(sizeof(AudioOutParameter) == 0x8, "AudioOutParameter is an invalid size");

struct AudioOutParameterInternal {
     u32_le sample_rate;
     u32_le channel_count;
     u32_le sample_format;
     u32_le state;
};
static_assert(sizeof(AudioOutParameterInternal) == 0x10,
              "AudioOutParameterInternal is an invalid size");

struct AudioOutBuffer {
     AudioOutBuffer* next;
     VAddr samples;
     u64 capacity;
     u64 size;
     u64 offset;
};
static_assert(sizeof(AudioOutBuffer) == 0x28, "AudioOutBuffer is an invalid size");

enum class State {
    Started,
    Stopped,
};

class System {
public:
    explicit System(Core::System& system, Kernel::KEvent* event, size_t session_id);
    ~System();

    std::string_view GetDefaultOutputDeviceName() const;

    Result IsConfigValid(std::string_view device_name, const AudioOutParameter& in_params) const;

    Result Initialize(std::string device_name, const AudioOutParameter& in_params,
                      Kernel::KProcess* handle, u64 applet_resource_user_id);

    Result Start();

    Result Stop();

    void Finalize();

    void StartSession();

    size_t GetSessionId() const;

    bool AppendBuffer(const AudioOutBuffer& buffer, u64 tag);

    void RegisterBuffers();

    void ReleaseBuffers();

    u32 GetReleasedBuffers(std::span<u64> tags);

    bool FlushAudioOutBuffers();

    u16 GetChannelCount() const;

    u32 GetSampleRate() const;

    SampleFormat GetSampleFormat() const;

    State GetState();

    std::string GetName() const;

    f32 GetVolume() const;

    void SetVolume(f32 volume);

    bool ContainsAudioBuffer(u64 tag) const;

    u32 GetBufferCount() const;

    u64 GetPlayedSampleCount() const;

    void CaptureSaveState(Common::SaveState::Archive& ar);
    bool ValidateSaveState(Common::SaveState::Archive& ar, u32 version, std::string& error) const;
    bool RestoreSaveState(Common::SaveState::Archive& ar, u32 version, std::string& error);
    void ResetForSaveState();

private:
    Core::System& system;
    Kernel::KProcess* handle{};
    u64 applet_resource_user_id{};
    Kernel::KEvent* buffer_event;
    size_t session_id{};
    std::unique_ptr<DeviceSession> session;
    AudioBuffers<BufferCount> buffers{BufferCount};
    u32 sample_rate{};
    SampleFormat sample_format{SampleFormat::PcmInt16};
    u16 channel_count{};
    std::atomic<State> state{State::Stopped};
    std::string name{};
    f32 volume{1.0f};
};

}
