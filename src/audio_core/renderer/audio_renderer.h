// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/system.h"
#include "core/hle/service/audio/errors.h"

namespace Core {
class System;
}

namespace Kernel {
class KTransferMemory;
class KProcess;
}

namespace AudioCore {
struct AudioRendererParameterInternal;

namespace Renderer {
class Manager;

class Renderer {
public:
    explicit Renderer(Core::System& system, Manager& manager, Kernel::KEvent* rendered_event);

    Result Initialize(const AudioRendererParameterInternal& params,
                      Kernel::KTransferMemory* transfer_memory, u64 transfer_memory_size,
                      Kernel::KProcess* process_handle, u64 applet_resource_user_id,
                      s32 session_id);

    void Finalize();

    System& GetSystem();

    void Start();

    void Stop();

    Result RequestUpdate(std::span<const u8> input, std::span<u8> performance,
                         std::span<u8> output);

private:
    Core::System& core;
    Manager& manager;
    bool initialized{};
    bool system_registered{};
    System system;
};

}
}
