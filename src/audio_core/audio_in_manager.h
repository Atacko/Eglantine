// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <mutex>
#include <vector>

#include "audio_core/renderer/audio_device.h"

namespace Core {
class System;
}

namespace AudioCore::AudioIn {
class In;

constexpr size_t MaxInSessions = 4;
class Manager : public std::enable_shared_from_this<Manager> {
public:
    explicit Manager(Core::System& system);
    ~Manager();

    Result AcquireSessionId(size_t& session_id);

    void ReleaseSessionId(size_t session_id);

    Result LinkToManager();

    void Start();

    void BufferReleaseAndRegister();

    u32 GetDeviceNames(std::span<Renderer::AudioDevice::AudioDeviceName> names, bool filter);

    Core::System& system;
    std::array<size_t, MaxInSessions> session_ids{};
    std::array<size_t, MaxInSessions> applet_resource_user_ids{};
    std::array<std::shared_ptr<In>, MaxInSessions> sessions{};
    size_t num_free_sessions{};
    size_t next_session_id{};
    size_t free_session_id{};
    bool linked_to_manager{};
    bool sessions_started{};
    std::recursive_mutex mutex{};
};

}
