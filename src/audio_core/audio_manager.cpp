// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>

#include "audio_core/audio_manager.h"
#include "common/thread.h"
#include "core/core.h"
#include "core/det_mode.h"
#include "core/hle/service/audio/errors.h"

namespace AudioCore {

AudioManager::AudioManager() {
    thread = std::jthread([this](std::stop_token stop_token) {
        Common::SetCurrentThreadName("AudioManager");
        std::unique_lock l{events.GetAudioEventLock()};
        events.ClearEvents();
        while (!stop_token.stop_requested()) {
            const auto timed_out{events.Wait(l, std::chrono::seconds(2))};
            if (events.CheckAudioEventSet(Event::Type::Max)) {
                break;
            }
            const bool det_mode = Core::Det::ModeActive();
            for (size_t i = 0; i < buffer_events.size(); i++) {
                const auto event_type = Event::Type(i);
                const bool host_runs = !det_mode || (event_type != Event::Type::AudioInManager &&
                                                     event_type != Event::Type::AudioOutManager);
                if (host_runs && (events.CheckAudioEventSet(event_type) || timed_out)) {
                    for (const auto& registration : buffer_events[i]) {
                        if (registration.func) {
                            registration.func();
                        }
                    }
                }
                events.SetAudioEvent(event_type, false);
            }
        }
    });
}

void AudioManager::Shutdown() {
    events.SetAudioEvent(Event::Type::Max, true);
    if (thread.joinable()) {
        thread.request_stop();
        thread.join();
    }
}

Result AudioManager::SetOutManager(const void* owner, BufferEventFunc buffer_func) {
    if (thread.joinable()) {
        std::scoped_lock l{lock, events.GetAudioEventLock()};
        const auto index{events.GetManagerIndex(Event::Type::AudioOutManager)};
        auto& registrations = buffer_events[index];
        const bool registered = std::ranges::any_of(
            registrations, [owner](const Registration& r) { return r.owner == owner; });
        if (!registered) {
            registrations.push_back({owner, std::move(buffer_func)});
            needs_update = true;
            events.SetAudioEvent(Event::Type::AudioOutManager, true);
        }
        return ResultSuccess;
    }
    return Service::Audio::ResultOperationFailed;
}

Result AudioManager::SetInManager(const void* owner, BufferEventFunc buffer_func) {
    if (thread.joinable()) {
        std::scoped_lock l{lock, events.GetAudioEventLock()};
        const auto index{events.GetManagerIndex(Event::Type::AudioInManager)};
        if (buffer_events[index].empty()) {
            buffer_events[index].push_back({owner, std::move(buffer_func)});
            needs_update = true;
            events.SetAudioEvent(Event::Type::AudioInManager, true);
        }
        return ResultSuccess;
    }
    return Service::Audio::ResultOperationFailed;
}

void AudioManager::ClearManager(const Event::Type type, const void* owner) {
    std::scoped_lock l{lock, events.GetAudioEventLock()};
    std::erase_if(buffer_events[events.GetManagerIndex(type)],
                  [owner](const Registration& r) { return r.owner == owner; });
}

void AudioManager::RunManagerNow(const Event::Type type) {
    std::scoped_lock l{lock, events.GetAudioEventLock()};
    for (const auto& registration : buffer_events[events.GetManagerIndex(type)]) {
        if (registration.func) {
            registration.func();
        }
    }
}

void AudioManager::SetEvent(const Event::Type type, const bool signalled) {
    events.SetAudioEvent(type, signalled);
}

}
