// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <boost/heap/fibonacci_heap.hpp>

#include "common/common_types.h"
#include "common/thread.h"
#include "common/cpu_features.h"

namespace Core::Timing {

using TimedCallback = std::function<std::optional<std::chrono::nanoseconds>(
    s64 time, std::chrono::nanoseconds ns_late)>;

struct EventType {
    explicit EventType(TimedCallback&& callback_, std::string&& name_)
        : callback{std::move(callback_)}, name{std::move(name_)}, sequence_number{0} {}

    TimedCallback callback;
    const std::string name;
    size_t sequence_number;
};

struct EventSnapshot {
    std::string name;
    u32 instance_index = 0;
    s64 time = 0;
    u64 fifo_order = 0;
    s64 reschedule_time = 0;
};

struct TimingStateSnapshot {
    u64 cpu_ticks = 0;
    s64 downcount = 0;
    s64 global_timer = 0;
    u64 event_fifo_id = 0;
    s64 pause_end_time = 0;
    std::vector<EventSnapshot> events;
};

enum class UnscheduleEventType {
    Wait,
    NoWait,
};

class CoreTiming {
public:
    CoreTiming();
    ~CoreTiming();

    CoreTiming(const CoreTiming&) = delete;
    CoreTiming(CoreTiming&&) = delete;

    CoreTiming& operator=(const CoreTiming&) = delete;
    CoreTiming& operator=(CoreTiming&&) = delete;

    void Initialize(std::function<void()>&& on_thread_init_);

    void ClearPendingEvents();

    [[nodiscard]] bool IsMulticore() const {
        return is_multicore;
    }

    void SetMulticore(bool is_multicore_) {
        is_multicore = is_multicore_;
    }

    void Pause(bool is_paused);

    void SyncPause(bool is_paused);

    bool IsRunning() const;

    void RequestStop();

    bool IsStopRequested() const {
        return stop_requested.load(std::memory_order_acquire);
    }

    bool HasStarted() const {
        return has_started;
    }

    bool HasPendingEvents() const;

    void ScheduleEvent(std::chrono::nanoseconds ns_into_future,
                       const std::shared_ptr<EventType>& event_type, bool absolute_time = false);

    void ScheduleLoopingEvent(std::chrono::nanoseconds start_time,
                              std::chrono::nanoseconds resched_time,
                              const std::shared_ptr<EventType>& event_type,
                              bool absolute_time = false);

    void UnscheduleEvent(const std::shared_ptr<EventType>& event_type,
                         UnscheduleEventType type = UnscheduleEventType::Wait);

    void AddTicks(u64 ticks_to_add);

    void AddExecutedCycles(u64 cycles);

    void SetExactCycles(bool exact) {
        exact_cycles = exact;
    }

    u64 CycleRemainder() const {
        return cycle_remainder;
    }

    u64 ExecutedCycles() const {
        return cpu_ticks.load(std::memory_order_relaxed) * 6 + cycle_remainder;
    }

    void ResetTicks();

    void Idle();

    bool SkipToNextEvent();

    std::optional<s64> NextEventTime() const;
    std::chrono::nanoseconds HostSafeNow() const;

    std::string NextEventName() const;

    s64 GetDowncount() const noexcept {
        return downcount;
    }

    u64 GetClockTicks() const;

    u64 GetGPUTicks() const;

    [[nodiscard]] std::chrono::microseconds GetGlobalTimeUs() const noexcept;
    [[nodiscard]] std::chrono::nanoseconds GetGlobalTimeNs() const noexcept;

    [[nodiscard]] u64 LastResumeTick() const noexcept {
        return static_cast<u64>(pause_end_time.load(std::memory_order_relaxed));
    }

    std::optional<s64> Advance();

    [[nodiscard]] TimingStateSnapshot CaptureState() const;

    [[nodiscard]] bool RestoreState(const TimingStateSnapshot& snapshot,
                                    std::string* out_missing_event = nullptr);

    [[nodiscard]] static std::shared_ptr<EventType> FindEventType(std::string_view name,
                                                                  std::size_t instance_index = 0);

    [[nodiscard]] static std::size_t CountEventTypes(std::string_view name);

#ifdef _WIN32
    void SetTimerResolutionNs(std::chrono::nanoseconds ns);
#endif

    struct Event;

    void Reset();

    using heap_t = boost::heap::fibonacci_heap<CoreTiming::Event, boost::heap::compare<std::greater<>>>;
    heap_t event_queue;
    s64 global_timer = 0;
#ifdef _WIN32
    s64 timer_resolution_ns;
#endif
    u64 event_fifo_id = 0;
    std::atomic<s64> pause_end_time{};
    std::atomic<u64> cpu_ticks{};
    s64 downcount{};
    u64 cycle_remainder{};
    bool exact_cycles{};
    Common::Event event{};
    Common::Event pause_event{};
    std::function<void()> on_thread_init{};
    std::jthread timer_thread;
    mutable std::mutex basic_lock;
    mutable std::mutex advance_lock;
    std::atomic<bool> paused{};
    std::atomic<bool> paused_set{};
    std::atomic<bool> wait_set{};
    std::atomic<bool> has_started{};
    std::atomic<bool> stop_requested{};
    bool is_multicore{};
};

std::shared_ptr<EventType> CreateEvent(std::string name, TimedCallback&& callback);

}
