// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <chrono>
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/present/free_frame_queue.h"

TEST_CASE("An owned unsignalled present frame does not block recycling another",
          "[video_core][present-free-queue]") {
    using namespace std::chrono_literals;
    int first = 1;
    int second = 2;
    std::deque<int*> frames{&first};
    std::mutex mutex;
    std::condition_variable available;
    std::promise<void> waiting;
    std::promise<void> signal;
    auto signal_future = signal.get_future();
    int* acquired{};
    std::jthread consumer([&] {
        acquired = Vulkan::AcquireFreeFrame(frames, mutex, available, [&](int*) {
            waiting.set_value();
            signal_future.wait();
        });
    });
    waiting.get_future().wait();
    auto recycled = std::async(std::launch::async, [&] {
        std::scoped_lock lock{mutex};
        frames.push_back(&second);
        available.notify_one();
    });
    const bool recycled_while_waiting = recycled.wait_for(1s) == std::future_status::ready;
    int* second_acquired{};
    if (recycled_while_waiting) {
        second_acquired = Vulkan::AcquireFreeFrame(frames, mutex, available, [](int*) {});
    }
    signal.set_value();
    consumer.join();
    recycled.get();
    CHECK(recycled_while_waiting);
    CHECK(acquired == &first);
    CHECK(second_acquired == &second);
}
