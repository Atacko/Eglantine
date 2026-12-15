// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <condition_variable>
#include <mutex>
#include <utility>

namespace Vulkan {

template <typename Queue, typename Wait>
auto AcquireFreeFrame(Queue& queue, std::mutex& mutex, std::condition_variable& available,
                      Wait&& wait) {
    const auto frame = [&] {
        std::unique_lock lock{mutex};
        available.wait(lock, [&] { return !queue.empty(); });
        const auto owned = queue.front();
        queue.pop_front();
        return owned;
    }();
    std::forward<Wait>(wait)(frame);
    return frame;
}

} // namespace Vulkan
