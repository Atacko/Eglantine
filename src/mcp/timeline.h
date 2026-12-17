// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Mcp {

enum class EventKind : u8 {
    Log,
    State,
    Input,
    Mark,
    Ipc,
    Svc,
    Unimplemented,
    Watch,
    Crash,
    Frame,
    Break,
};

std::string_view EventKindName(EventKind kind);
std::optional<EventKind> EventKindFromName(std::string_view name);

struct Event {
    u64 seq = 0;
    u64 time_us = 0;
    u64 frame = 0;
    EventKind kind = EventKind::Log;
    u8 level = 0;
    std::string source;
    std::string message;
};

class Timeline {
public:
    using FrameSource = std::function<u64()>;

    explicit Timeline(size_t capacity = 65536, FrameSource frame_source = {});

    u64 Push(EventKind kind, u8 level, std::string source, std::string message);

    struct Query {
        u64 since_seq = 0;
        std::vector<EventKind> kinds;
        int min_level = -1;
        std::string source_prefix;
        std::string contains;
        size_t limit = 200;
    };
    struct QueryResult {
        std::vector<Event> events;
        u64 next_seq = 0;
        u64 dropped = 0;
        bool truncated = false;
    };

    [[nodiscard]] QueryResult Read(const Query& query) const;

    std::optional<Event> WaitFor(const Query& query, std::chrono::milliseconds timeout) const;

    [[nodiscard]] u64 LastSeq() const;

    void Close();
    void Reopen();
    [[nodiscard]] bool IsClosed() const;
    [[nodiscard]] size_t Capacity() const {
        return ring.size();
    }

    [[nodiscard]] static bool Matches(const Event& event, const Query& query);

private:
    FrameSource frame_source;
    std::chrono::steady_clock::time_point start;
    mutable std::mutex mutex;
    mutable std::condition_variable cv;
    mutable std::atomic<u32> waiters{0};
    std::vector<Event> ring;
    u64 last_seq = 0;
    bool closed = false;
};

}
