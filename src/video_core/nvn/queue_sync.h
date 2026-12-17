// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

#include "common/common_types.h"
#include "video_core/nvn/sink.h"

namespace VideoCommon::Nvn {


inline constexpr u32 EVENT_SIGNAL_WRITE = 0;
inline constexpr u32 EVENT_SIGNAL_ADD = 1;
inline constexpr u32 EVENT_WAIT_EQUAL = 0;
inline constexpr u32 EVENT_WAIT_GEQUAL_WRAP = 1;

struct SignalPoint {
    u32 queue = 0;
    u64 value = 0;
    friend bool operator==(const SignalPoint&, const SignalPoint&) = default;
};

class EventModel {
public:
    using ReadGuestWord = std::function<std::optional<u32>(u64 address)>;

    explicit EventModel(ReadGuestWord read) : read_guest{std::move(read)} {}

    [[nodiscard]] static bool Satisfies(u32 value, u32 mode, u32 target);

    void Signal(u64 address, u32 mode, u32 value, SignalPoint point);

    void CpuChange(u64 address, EventCpuChange change, u32 value);

    struct WaitCheck {
        bool satisfied = false;
        u32 current = 0;
    };
    WaitCheck Wait(u64 address, u32 mode, u32 target, std::vector<SignalPoint>& dependencies);

    [[nodiscard]] u32 Value(u64 address);

    [[nodiscard]] size_t Size() const noexcept {
        return events.size();
    }

private:
    struct Event {
        u32 value = 0;
        std::vector<SignalPoint> points;
    };
    Event& Find(u64 address);
    static void Join(Event& event, SignalPoint point);

    ReadGuestWord read_guest;
    std::map<u64, Event> events;
};

class StreamItem {
public:
    virtual ~StreamItem() = default;

    struct Step {
        bool done = false;
        bool progressed = false;
    };
    virtual Step Advance(bool release) = 0;
    [[nodiscard]] virtual u64 Order() const = 0;
};

class StreamScheduler {
public:
    using Clock = std::chrono::steady_clock;

    explicit StreamScheduler(Clock::duration timeout_duration) : timeout{timeout_duration} {}

    void Push(u32 queue, std::unique_ptr<StreamItem> item, Clock::time_point now);

    void Pump(bool release_old, Clock::time_point now);

    [[nodiscard]] bool Idle() const noexcept {
        return pending == 0;
    }
    [[nodiscard]] size_t Pending() const noexcept {
        return pending;
    }
    [[nodiscard]] u64 Released() const noexcept {
        return released;
    }
    void Clear();

private:
    struct Entry {
        std::unique_ptr<StreamItem> item;
        Clock::time_point since;
    };

    Clock::duration timeout;
    std::map<u32, std::deque<Entry>> streams;
    size_t pending = 0;
    u64 released = 0;
};

}
