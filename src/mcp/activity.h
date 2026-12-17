// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once


#include <chrono>
#include <mutex>
#include <string>

#include "common/common_types.h"

namespace Mcp {

struct ActivityState {
    std::string last_tool;
    std::chrono::steady_clock::time_point last_tool_time{};
    u64 tool_calls = 0;

    bool recording = false;
    std::string record_name;
    u64 record_frames = 0;
    u64 record_checkpoints = 0;

    std::string route;
    std::string route_state;
    size_t route_step = 0;
    size_t route_total = 0;
    std::string route_detail;
    std::chrono::steady_clock::time_point route_changed{};
};

class Activity {
public:
    static Activity& Get() {
        static Activity instance;
        return instance;
    }

    template <typename Fn>
    void Update(Fn&& fn) {
        std::scoped_lock lock{mutex};
        fn(state);
    }

    [[nodiscard]] ActivityState Snapshot() {
        std::scoped_lock lock{mutex};
        return state;
    }

private:
    std::mutex mutex;
    ActivityState state;
};

}
