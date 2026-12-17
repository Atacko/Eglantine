// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <memory>
#include <mutex>

#include "common/polyfill_thread.h"

#include "audio_core/common/common.h"
#include "audio_core/renderer/system_manager.h"
#include "core/hle/service/audio/errors.h"

namespace Core {
class System;
}

namespace AudioCore {
struct AudioRendererParameterInternal;

namespace Renderer {
class Manager {
public:
    explicit Manager(Core::System& system);
    ~Manager();

    void Stop();

    SystemManager& GetSystemManager();

    Result GetWorkBufferSize(const AudioRendererParameterInternal& params, u64& out_count) const;

    s32 GetSessionId();

    u32 GetSessionCount() const;

    bool AddSystem(System& system);

    bool RemoveSystem(System& system);

    void ReleaseSessionId(s32 session_id);

private:
    Core::System& system;
    std::array<s32, MaxRendererSessions> session_ids{};
    u32 session_count{};
    mutable std::mutex session_lock{};
    std::unique_ptr<SystemManager> system_manager{};
};

}
}
