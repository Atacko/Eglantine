// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "common/polyfill_thread.h"

#include "audio_core/audio_event.h"

union Result;

namespace AudioCore {

class AudioManager {
    using BufferEventFunc = std::function<void()>;

public:
    explicit AudioManager();

    void Shutdown();

    Result SetOutManager(const void* owner, BufferEventFunc buffer_func);

    Result SetInManager(const void* owner, BufferEventFunc buffer_func);

    void ClearManager(Event::Type type, const void* owner);

    void SetEvent(Event::Type type, bool signalled);

    void RunManagerNow(Event::Type type);

private:
    bool needs_update{};
    Event events{};
    struct Registration {
        const void* owner{};
        BufferEventFunc func{};
    };
    std::array<std::vector<Registration>, 3> buffer_events{};
    std::mutex lock{};
    std::jthread thread;
};

}
