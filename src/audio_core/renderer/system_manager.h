// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include "audio_core/renderer/system.h"

namespace Core {
namespace Timing {
struct EventType;
}
class System;
}

namespace AudioCore::ADSP {
class ADSP;
namespace AudioRenderer {
class AudioRenderer;
}
}

namespace AudioCore::Renderer {

class SystemManager {
public:
    explicit SystemManager(Core::System& core);
    ~SystemManager();

    void InitializeUnsafe();

    void Stop();

    bool Add(System& system);

    bool Remove(System& system);

private:
    Core::System& core;
    std::list<System*> systems{};
    std::jthread thread;
    std::mutex mutex1{};
    std::mutex mutex2{};
    std::atomic<bool> active{};
    ::AudioCore::ADSP::AudioRenderer::AudioRenderer& audio_renderer;
};

}
