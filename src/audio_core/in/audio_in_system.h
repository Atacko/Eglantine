// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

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

namespace AudioCore::AudioIn {

constexpr SessionTypes SessionType = SessionTypes::AudioIn;

struct AudioInParameter {
     s32_le sample_rate;
     u16_le channel_count;
     u16_le reserved;
};
static_assert(sizeof(AudioInParameter) == 0x8, "AudioInParameter is an invalid size");

struct AudioInParameterInternal {
     u32_le sample_rate;
     u32_le channel_count;
     u32_le sample_format;
     u32_le state;
};
static_assert(sizeof(AudioInParameterInternal) == 0x10,
              "AudioInParameterInternal is an invalid size");

struct AudioInBuffer {
     AudioInBuffer* next;
     VAddr samples;
     u64 capacity;
     u64 size;
     u64 offset;
};
static_assert(sizeof(AudioInBuffer) == 0x28, "AudioInBuffer is an invalid size");

enum class State {
    Started,
    Stopped,
};

class System {
public:
    explicit System(Core::System& system, Kernel::KEvent* event, size_t session_id);
    ~System();

    std::string_view GetDefaultDeviceName() const;

    std::string_view GetDefaultUacDeviceName() const;

    Result IsConfigValid(std::string_view device_name, const AudioInParameter& in_params) const;

    Result Initialize(std::string device_name, const AudioInParameter& in_params,
                      Kernel::KProcess* handle, u64 applet_resource_user_id);

    Result Start();

    Result Stop();

    void Finalize();

    void StartSession();

    size_t GetSessionId() const;

    bool AppendBuffer(const AudioInBuffer& buffer, u64 tag);

    void RegisterBuffers();

    void ReleaseBuffers();

    u32 GetReleasedBuffers(std::span<u64> tags);

    bool FlushAudioInBuffers();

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

    bool IsUac() const;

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
    bool is_uac{false};
};

}
