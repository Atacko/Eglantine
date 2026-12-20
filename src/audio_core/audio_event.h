// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace AudioCore {
class Event {
public:
    enum class Type {
        AudioInManager,
        AudioOutManager,
        FinalOutputRecorderManager,
        Max,
    };

    size_t GetManagerIndex(Type type) const;

    void SetAudioEvent(Type type, bool signalled);

    bool CheckAudioEventSet(Type type) const;

    std::mutex& GetAudioEventLock();

    std::condition_variable_any& GetAudioEvent();

    bool Wait(std::unique_lock<std::mutex>& l, std::chrono::seconds timeout);

    void ClearEvents();

private:
    std::mutex event_lock;
    std::array<std::atomic<bool>, 4> events_signalled;
    std::condition_variable_any manager_event;
};

}
