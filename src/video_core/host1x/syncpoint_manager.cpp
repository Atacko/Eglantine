// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <limits>

#include "video_core/host1x/syncpoint_manager.h"

namespace Tegra {

namespace Host1x {

SyncpointManager::ActionHandle SyncpointManager::RegisterAction(
    std::atomic<u32>& syncpoint, std::list<RegisteredAction>& action_storage, u32 expected_value,
    std::function<void()>&& action) {
    if (syncpoint.load(std::memory_order_acquire) >= expected_value) {
        action();
        return {};
    }

    std::scoped_lock lk(guard);
    if (syncpoint.load(std::memory_order_relaxed) >= expected_value) {
        action();
        return {};
    }
    auto it = action_storage.begin();
    while (it != action_storage.end()) {
        if (it->expected_value >= expected_value) {
            break;
        }
        ++it;
    }
    return action_storage.emplace(it, expected_value, std::move(action));
}

void SyncpointManager::DeregisterAction(std::list<RegisteredAction>& action_storage,
                                        const ActionHandle& handle) {
    std::scoped_lock lk(guard);

    for (auto it = action_storage.begin(); it != action_storage.end(); it++) {
        if (it == handle) {
            action_storage.erase(it);
            return;
        }
    }
}

void SyncpointManager::DeregisterGuestAction(u32 syncpoint_id, const ActionHandle& handle) {
    DeregisterAction(guest_action_storage[syncpoint_id], handle);
}

void SyncpointManager::DeregisterHostAction(u32 syncpoint_id, const ActionHandle& handle) {
    DeregisterAction(host_action_storage[syncpoint_id], handle);
}

void SyncpointManager::IncrementGuest(u32 syncpoint_id) {
    Increment(syncpoints_guest[syncpoint_id], wait_guest_cv, guest_action_storage[syncpoint_id],
              syncpoint_id);
}

void SyncpointManager::SetGuestMirror(GuestMirror mirror) {
    std::scoped_lock lk(guard);
    guest_mirror = std::move(mirror);
}

void SyncpointManager::SetGuestValueForSaveState(u32 syncpoint_id, u32 value) {
    std::scoped_lock lk(guard);
    if (guest_mirror) {
        guest_mirror(syncpoint_id, value);
    }
    syncpoints_guest[syncpoint_id].store(value, std::memory_order_release);
}

void SyncpointManager::RewindForSaveState(u32 syncpoint_id, u32 guest_value, u32 host_value) {
    std::scoped_lock lk(guard);
    const auto rewind = [](std::atomic<u32>& syncpoint, std::list<RegisteredAction>& actions,
                           u32 value) {
        const u32 back = syncpoint.load(std::memory_order_relaxed) - value;
        for (auto& action : actions) {
            action.expected_value -= back;
        }
        syncpoint.store(value, std::memory_order_release);
    };
    if (guest_mirror) {
        guest_mirror(syncpoint_id, guest_value);
    }
    rewind(syncpoints_guest[syncpoint_id], guest_action_storage[syncpoint_id], guest_value);
    rewind(syncpoints_host[syncpoint_id], host_action_storage[syncpoint_id], host_value);
}

bool SyncpointManager::HasPendingHostActions(u32 syncpoint_id) const {
    std::scoped_lock lk(guard);
    return !host_action_storage[syncpoint_id].empty();
}

void SyncpointManager::AdvanceForSaveState(u32 syncpoint_id, u32 guest_value, u32 host_value) {
    std::scoped_lock lk(guard);
    const auto run_due = [](std::list<RegisteredAction>& actions, u32 value) {
        auto it = actions.begin();
        while (it != actions.end() && it->expected_value <= value) {
            it->action();
            it = actions.erase(it);
        }
    };
    const auto advance = [&](std::atomic<u32>& syncpoint, std::condition_variable& wait_cv,
                             std::list<RegisteredAction>& actions, u32 value,
                             std::optional<u32> mirrored_id) {
        const u32 from = syncpoint.load(std::memory_order_relaxed);
        if (from == value) {
            return;
        }
        if (value < from) {
            constexpr u32 PreWrap = std::numeric_limits<u32>::max();
            if (mirrored_id && guest_mirror) {
                guest_mirror(*mirrored_id, PreWrap);
            }
            syncpoint.store(PreWrap, std::memory_order_release);
            run_due(actions, PreWrap);
        }
        if (mirrored_id && guest_mirror) {
            guest_mirror(*mirrored_id, value);
        }
        syncpoint.store(value, std::memory_order_release);
        run_due(actions, value);
        wait_cv.notify_all();
    };
    advance(syncpoints_guest[syncpoint_id], wait_guest_cv, guest_action_storage[syncpoint_id],
            guest_value, syncpoint_id);
    advance(syncpoints_host[syncpoint_id], wait_host_cv, host_action_storage[syncpoint_id],
            host_value, std::nullopt);
}

void SyncpointManager::IncrementHost(u32 syncpoint_id) {
    Increment(syncpoints_host[syncpoint_id], wait_host_cv, host_action_storage[syncpoint_id]);
}

void SyncpointManager::WaitGuest(u32 syncpoint_id, u32 expected_value) {
    Wait(syncpoints_guest[syncpoint_id], wait_guest_cv, expected_value);
}

void SyncpointManager::WaitHost(u32 syncpoint_id, u32 expected_value) {
    Wait(syncpoints_host[syncpoint_id], wait_host_cv, expected_value);
}

void SyncpointManager::Increment(std::atomic<u32>& syncpoint, std::condition_variable& wait_cv,
                                 std::list<RegisteredAction>& action_storage,
                                 std::optional<u32> mirrored_id) {
    std::scoped_lock lk(guard);
    if (mirrored_id && guest_mirror) {
        guest_mirror(*mirrored_id, syncpoint.load(std::memory_order_relaxed) + 1);
    }
    const u32 new_value{syncpoint.fetch_add(1, std::memory_order_acq_rel) + 1};
    auto it = action_storage.begin();
    while (it != action_storage.end()) {
        if (it->expected_value > new_value) {
            break;
        }
        it->action();
        it = action_storage.erase(it);
    }
    wait_cv.notify_all();
}

void SyncpointManager::Wait(std::atomic<u32>& syncpoint, std::condition_variable& wait_cv,
                            u32 expected_value) {
    const auto pred = [&]() { return syncpoint.load(std::memory_order_acquire) >= expected_value; };
    if (pred()) {
        return;
    }

    std::unique_lock lk(guard);
    wait_cv.wait(lk, pred);
}

}

}
