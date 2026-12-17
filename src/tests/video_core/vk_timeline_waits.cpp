// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <atomic>
#include <chrono>
#include <future>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/vk_nx2_sync.h"

TEST_CASE("A failed Vulkan timeline wait releases callers sharing the tick", "[vk_timeline]") {
    using namespace std::chrono_literals;
    constexpr uint64_t tick = 7;
    Vulkan::Nx2Sync::TimelineWaits waits;
    std::promise<void> leader_waiting;
    std::promise<void> release_leader;
    auto release = release_leader.get_future();
    const auto refresh = [] { return VK_SUCCESS; };
    const auto incomplete = [](uint64_t) { return false; };

    auto leader = std::async(std::launch::async, [&] {
        return waits.Run(tick, incomplete, refresh, [&](uint64_t) {
            leader_waiting.set_value();
            release.wait();
            return VK_ERROR_DEVICE_LOST;
        });
    });
    leader_waiting.get_future().wait();

    std::promise<void> follower_joined;
    auto joined = follower_joined.get_future();
    std::atomic<bool> follower_waited{};
    auto follower = std::async(std::launch::async, [&] {
        unsigned checks{};
        const auto pending = [&](uint64_t) {
            if (++checks == 4) {
                follower_joined.set_value();
            }
            return false;
        };
        const auto slow_refresh = [] {
            std::this_thread::sleep_for(1ms);
            return VK_SUCCESS;
        };
        return waits.Run(tick, pending, slow_refresh, [&](uint64_t) {
            follower_waited.store(true);
            return VK_ERROR_UNKNOWN;
        });
    });
    const auto joined_status = joined.wait_for(2s);
    release_leader.set_value();

    REQUIRE(joined_status == std::future_status::ready);
    REQUIRE(leader.get() == VK_ERROR_DEVICE_LOST);
    REQUIRE(follower.get() == VK_ERROR_DEVICE_LOST);
    REQUIRE_FALSE(follower_waited.load());

    bool complete = false;
    const auto is_free = [&](uint64_t) { return complete; };
    REQUIRE(waits.Run(tick, is_free, refresh, [&](uint64_t) {
        complete = true;
        return VK_SUCCESS;
    }) == VK_SUCCESS);
    REQUIRE(complete);
}
