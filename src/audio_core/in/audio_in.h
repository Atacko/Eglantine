// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <memory>
#include <mutex>

#include "audio_core/in/audio_in_system.h"

namespace Core {
class System;
}

namespace Kernel {
class KEvent;
class KReadableEvent;
}

namespace AudioCore::AudioIn {
class Manager;

class In {
public:
    explicit In(Core::System& system, Manager& manager, Kernel::KEvent* event, size_t session_id);

    void Free();

    System& GetSystem();

    AudioIn::State GetState();

    Result StartSystem();

    void StartSession();

    Result StopSystem();

    Result AppendBuffer(const AudioInBuffer& buffer, u64 tag);

    void ReleaseAndRegisterBuffers();

    bool FlushAudioInBuffers();

    u32 GetReleasedBuffers(std::span<u64> tags);

    Kernel::KReadableEvent& GetBufferEvent();

    f32 GetVolume() const;

    void SetVolume(f32 volume);

    bool ContainsAudioBuffer(u64 tag) const;

    u32 GetBufferCount() const;

    u64 GetPlayedSampleCount() const;

private:
    std::shared_ptr<Manager> manager_keep_alive;
    Manager& manager;
    std::recursive_mutex& parent_mutex;
    Kernel::KEvent* event;
    System system;
};

}
