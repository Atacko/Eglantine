// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>
#include "common/cpu_features.h"
#include "common/logging.h"

#ifdef _WIN32
#include "common/windows/timer_resolution.h"
#endif

#include "common/settings.h"
#include "core/core_timing.h"
#include "core/det_mode.h"
#include "core/hardware_properties.h"

namespace Core::Timing {

constexpr s64 MAX_SLICE_LENGTH = 10000;

constexpr u32 CPU_CLOCK_BASE_MHZ = 1020;
constexpr u32 CPU_CLOCK_BOOST_MHZ = 1734;
constexpr u32 CPU_CLOCK_OVERCLOCK_MHZ = 2040;

constexpr u32 CpuClockTargetMhz(Settings::CpuClock clock) {
    switch (clock) {
    case Settings::CpuClock::Boost:
        return CPU_CLOCK_BOOST_MHZ;
    case Settings::CpuClock::Overclock:
        return CPU_CLOCK_OVERCLOCK_MHZ;
    default:
        return CPU_CLOCK_BASE_MHZ;
    }
}

namespace {

struct EventRegistry {
    std::mutex mutex;
    std::map<std::string, std::vector<std::weak_ptr<EventType>>, std::less<>> by_name;
};

EventRegistry& GetEventRegistry() {
    static EventRegistry registry;
    return registry;
}

void PruneExpired(std::vector<std::weak_ptr<EventType>>& entries) {
    std::erase_if(entries, [](const std::weak_ptr<EventType>& weak) { return weak.expired(); });
}

s64 SaturatingAdd(s64 base, s64 delta) noexcept {
    if (delta > 0 && base > (std::numeric_limits<s64>::max)() - delta) {
        return (std::numeric_limits<s64>::max)();
    }
    if (delta < 0 && base < (std::numeric_limits<s64>::min)() - delta) {
        return (std::numeric_limits<s64>::min)();
    }
    return base + delta;
}

u32 FindEventRegistrationIndex(const EventType* target) {
    auto& registry = GetEventRegistry();
    std::scoped_lock lk{registry.mutex};
    const auto it = registry.by_name.find(target->name);
    if (it == registry.by_name.end()) {
        return 0;
    }
    PruneExpired(it->second);
    for (std::size_t i = 0; i < it->second.size(); ++i) {
        if (it->second[i].lock().get() == target) {
            return static_cast<u32>(i);
        }
    }
    return 0;
}

}

std::shared_ptr<EventType> CreateEvent(std::string name, TimedCallback&& callback) {
    auto event_type = std::make_shared<EventType>(std::move(callback), std::move(name));
    auto& registry = GetEventRegistry();
    std::scoped_lock lk{registry.mutex};
    auto& entries = registry.by_name[event_type->name];
    PruneExpired(entries);
    if (!entries.empty()) {
        LOG_DEBUG(Core, "CoreTiming: duplicate live event name '{}'", event_type->name);
    }
    entries.push_back(event_type);
    return event_type;
}

struct CoreTiming::Event {
    s64 time;
    u64 fifo_order;
    std::weak_ptr<EventType> type;
    s64 reschedule_time;
    heap_t::handle_type handle{};

    friend bool operator>(const Event& left, const Event& right) {
        return std::tie(left.time, left.fifo_order) > std::tie(right.time, right.fifo_order);
    }

    friend bool operator<(const Event& left, const Event& right) {
        return std::tie(left.time, left.fifo_order) < std::tie(right.time, right.fifo_order);
    }
};

CoreTiming::CoreTiming() = default;
CoreTiming::~CoreTiming() {
    Reset();
}

void CoreTiming::Initialize(std::function<void()>&& on_thread_init_) {
    Reset();
    stop_requested.store(false, std::memory_order_release);
    on_thread_init = std::move(on_thread_init_);
    event_fifo_id = 0;
    cpu_ticks.store(0, std::memory_order_relaxed);
    cycle_remainder = 0;
    if (is_multicore) {
        timer_thread = std::jthread([this](std::stop_token stop_token) {
            Common::SetCurrentThreadName("HostTiming");
            Common::SetCurrentThreadPriority(Common::ThreadPriority::Critical);
            Common::SetCurrentThreadToPerformanceCores();
            on_thread_init();
            has_started = true;

            while (!stop_token.stop_requested()) {
                while (!paused && !stop_token.stop_requested()) {
                    paused_set = false;
                    if (auto const next_time = Advance(); next_time) {
                        auto const wait_time = *next_time - GetGlobalTimeNs().count();
                        if (wait_time > 0) {
                            event.WaitFor(std::chrono::nanoseconds(wait_time));
                        }
                    } else {
                        wait_set = true;
                        event.Wait();
                    }
                    wait_set = false;
                }
                paused_set = true;
                pause_event.Wait();
            }
        });
    }
}

void CoreTiming::ClearPendingEvents() {
    std::scoped_lock lock{advance_lock, basic_lock};
    event_queue.clear();
    event.Set();
}

void CoreTiming::RequestStop() {
    stop_requested.store(true, std::memory_order_release);
    event.Set();
    pause_event.Set();
}

void CoreTiming::Pause(bool is_paused) {
    paused = is_paused;
    pause_event.Set();

    if (!is_paused) {
        pause_end_time = GetGlobalTimeNs().count();
    }
}

void CoreTiming::SyncPause(bool is_paused) {
    if (is_paused == paused && paused_set == paused) {
        return;
    }

    Pause(is_paused);
    if (timer_thread.joinable()) {
        if (!is_paused) {
            pause_event.Set();
        }
        event.Set();
        while (paused_set != is_paused)
            ;
    }

    if (!is_paused) {
        pause_end_time = GetGlobalTimeNs().count();
    }
}

bool CoreTiming::IsRunning() const {
    return !paused_set;
}

bool CoreTiming::HasPendingEvents() const {
    std::scoped_lock lock{basic_lock};
    return !(wait_set && event_queue.empty());
}

std::chrono::nanoseconds CoreTiming::HostSafeNow() const {
    if (Core::Det::ModeActive() && !Core::Det::OnCpuThread()) {
        if (const auto request_time = Core::Det::CurrentRequestTimeNs()) {
            return std::chrono::nanoseconds{*request_time};
        }
    }
    return GetGlobalTimeNs();
}

void CoreTiming::ScheduleEvent(std::chrono::nanoseconds ns_into_future,
                               const std::shared_ptr<EventType>& event_type, bool absolute_time) {
    std::chrono::nanoseconds next_time;
    {
        std::scoped_lock scope{basic_lock};
        next_time = absolute_time ? ns_into_future : HostSafeNow() + ns_into_future;

        auto h{event_queue.emplace(Event{next_time.count(), event_fifo_id++, event_type, 0})};
        (*h).handle = h;
    }
    if (Core::Det::ModeActive() && !Core::Det::OnCpuThread()) {
        Core::Det::NoteHostSchedule(event_type->name, next_time.count());
    }

    event.Set();
}

void CoreTiming::ScheduleLoopingEvent(std::chrono::nanoseconds start_time,
                                      std::chrono::nanoseconds resched_time,
                                      const std::shared_ptr<EventType>& event_type,
                                      bool absolute_time) {
    std::chrono::nanoseconds next_time;
    {
        std::scoped_lock scope{basic_lock};
        next_time = absolute_time ? start_time : HostSafeNow() + start_time;

        auto h{event_queue.emplace(
            Event{next_time.count(), event_fifo_id++, event_type, resched_time.count()})};
        (*h).handle = h;
    }
    if (Core::Det::ModeActive() && !Core::Det::OnCpuThread()) {
        Core::Det::NoteHostSchedule(event_type->name, next_time.count());
    }

    event.Set();
}

void CoreTiming::UnscheduleEvent(const std::shared_ptr<EventType>& event_type,
                                 UnscheduleEventType type) {
    {
        std::scoped_lock lk{basic_lock};

        std::vector<heap_t::handle_type> to_remove;
        for (auto itr = event_queue.begin(); itr != event_queue.end(); itr++) {
            const Event& e = *itr;
            if (e.type.lock().get() == event_type.get()) {
                to_remove.push_back(itr->handle);
            }
        }

        for (auto& h : to_remove) {
            event_queue.erase(h);
        }

        event_type->sequence_number++;
    }

    if (type == UnscheduleEventType::Wait) {
        std::scoped_lock lk{advance_lock};
    }
}

static u64 GetNextTickCount(u64 next_ticks) {
    if (Settings::values.use_custom_cpu_ticks.GetValue()) {
        return Settings::values.cpu_ticks.GetValue();
    }
    return next_ticks;
}

void CoreTiming::AddTicks(u64 ticks_to_add) {
    const u64 ticks = GetNextTickCount(ticks_to_add);
    cpu_ticks.store(cpu_ticks.load(std::memory_order_relaxed) + ticks, std::memory_order_relaxed);
    downcount -= static_cast<s64>(ticks);
}

void CoreTiming::AddExecutedCycles(u64 cycles) {
    if (exact_cycles) {
        cycles += cycle_remainder;
        cycle_remainder = cycles % Core::Hardware::NUM_CPU_CORES;
        const u64 ticks = cycles / Core::Hardware::NUM_CPU_CORES;
        cpu_ticks.store(cpu_ticks.load(std::memory_order_relaxed) + ticks,
                        std::memory_order_relaxed);
        downcount -= static_cast<s64>(ticks);
        return;
    }
    AddTicks(std::max<u64>(cycles / Core::Hardware::NUM_CPU_CORES, 1));
}

void CoreTiming::Idle() {
    AddTicks(1000U);
}

bool CoreTiming::SkipToNextEvent() {
    s64 next;
    {
        std::scoped_lock lock{basic_lock};
        if (event_queue.empty()) {
            return false;
        }
        next = event_queue.top().time;
    }
    const s64 now = GetGlobalTimeNs().count();
    if (next <= now) {
        return true;
    }
    using Ratio = Common::WallClock::CPUTickToNsRatio;
    const u64 current_ticks = cpu_ticks.load(std::memory_order_relaxed);
    u64 ticks = (static_cast<u64>(next - now) * Ratio::den + Ratio::num - 1) / Ratio::num;
    while (static_cast<s64>(Common::WallClock::CPUTickToNS(current_ticks + ticks)) < next) {
        ++ticks;
    }
    cpu_ticks.store(current_ticks + ticks, std::memory_order_relaxed);
    downcount -= static_cast<s64>(ticks);
    return true;
}

std::optional<s64> CoreTiming::NextEventTime() const {
    std::scoped_lock lock{basic_lock};
    if (event_queue.empty()) {
        return std::nullopt;
    }
    return event_queue.top().time;
}

std::string CoreTiming::NextEventName() const {
    std::scoped_lock lock{basic_lock};
    if (event_queue.empty()) {
        return {};
    }
    const auto type = event_queue.top().type.lock();
    return type ? type->name : std::string{"(gone)"};
}

void CoreTiming::ResetTicks() {
    downcount = MAX_SLICE_LENGTH;
}

u64 CoreTiming::GetClockTicks() const {
    u64 fres = is_multicore
                   ? Common::g_wall_clock.GetCNTPCT()
                   : Common::g_wall_clock.CPUTickToGuestCNTPCT(
                         cpu_ticks.load(std::memory_order_relaxed));
    if (const u32 target = CpuClockTargetMhz(Settings::values.cpu_clock.GetValue());
        target != CPU_CLOCK_BASE_MHZ && !Settings::CurrentProgramIsSwitch2()) {
        fres = fres * target / CPU_CLOCK_BASE_MHZ;
    }
    if (::Settings::values.sync_core_speed.GetValue()) {
        auto const ticks = f64(fres);
        auto const speed_limit = f64(Settings::SpeedLimit()) * 0.01;
        return u64(ticks / speed_limit);
    }
    return fres;
}

u64 CoreTiming::GetGPUTicks() const {
    return is_multicore
        ? Common::g_wall_clock.GetGPUTick()
        : Common::WallClock::CPUTickToGPUTick(cpu_ticks.load(std::memory_order_relaxed));
}

std::optional<s64> CoreTiming::Advance() {
    if (IsStopRequested()) {
        return std::nullopt;
    }

    std::scoped_lock lock{advance_lock, basic_lock};
    global_timer = GetGlobalTimeNs().count();

    while (!event_queue.empty() && event_queue.top().time <= global_timer) {
        if (exact_cycles && Core::Det::RepliesHeld()) {
            break;
        }
        const Event& evt = event_queue.top();

        if (const auto event_type{evt.type.lock()}) {
            const auto evt_time = evt.time;
            const auto evt_sequence_num = event_type->sequence_number;

            if (evt.reschedule_time == 0) {
                event_queue.pop();

                basic_lock.unlock();

                event_type->callback(
                    evt_time, std::chrono::nanoseconds{GetGlobalTimeNs().count() - evt_time});

                basic_lock.lock();
            } else {
                basic_lock.unlock();

                const auto new_schedule_time{event_type->callback(
                    evt_time, std::chrono::nanoseconds{GetGlobalTimeNs().count() - evt_time})};

                basic_lock.lock();

                if (evt_sequence_num != event_type->sequence_number) {
                    continue;
                }

                const auto next_schedule_time{new_schedule_time.has_value()
                                                  ? new_schedule_time.value().count()
                                                  : evt.reschedule_time};

                auto next_time{SaturatingAdd(evt.time, next_schedule_time)};
                const s64 resumed = pause_end_time.load(std::memory_order_relaxed);
                if (evt.time < resumed) {
                    next_time = SaturatingAdd(resumed, next_schedule_time);
                }

                event_queue.update(evt.handle, Event{next_time, event_fifo_id++, evt.type,
                                                     next_schedule_time, evt.handle});
            }
        }

        global_timer = GetGlobalTimeNs().count();
    }

    if (!event_queue.empty()) {
        return event_queue.top().time;
    } else {
        return std::nullopt;
    }
}

std::shared_ptr<EventType> CoreTiming::FindEventType(std::string_view name,
                                                     std::size_t instance_index) {
    auto& registry = GetEventRegistry();
    std::scoped_lock lk{registry.mutex};
    const auto it = registry.by_name.find(name);
    if (it == registry.by_name.end()) {
        return nullptr;
    }
    PruneExpired(it->second);
    if (instance_index >= it->second.size()) {
        return nullptr;
    }
    return it->second[instance_index].lock();
}

std::size_t CoreTiming::CountEventTypes(std::string_view name) {
    auto& registry = GetEventRegistry();
    std::scoped_lock lk{registry.mutex};
    const auto it = registry.by_name.find(name);
    if (it == registry.by_name.end()) {
        return 0;
    }
    PruneExpired(it->second);
    return it->second.size();
}

TimingStateSnapshot CoreTiming::CaptureState() const {
    TimingStateSnapshot snapshot{};
    std::vector<std::shared_ptr<EventType>> event_types;
    {
        std::scoped_lock lock{advance_lock, basic_lock};
        snapshot.cpu_ticks = cpu_ticks;
        snapshot.downcount = downcount;
        snapshot.global_timer = global_timer;
        snapshot.event_fifo_id = event_fifo_id;
        snapshot.pause_end_time = pause_end_time.load(std::memory_order_relaxed);
        snapshot.events.reserve(event_queue.size());
        event_types.reserve(event_queue.size());
        for (const Event& evt : event_queue) {
            auto event_type = evt.type.lock();
            if (!event_type) {
                continue;
            }
            snapshot.events.push_back(EventSnapshot{
                .name = event_type->name,
                .instance_index = 0,
                .time = evt.time,
                .fifo_order = evt.fifo_order,
                .reschedule_time = evt.reschedule_time,
            });
            event_types.push_back(std::move(event_type));
        }
    }

    for (std::size_t i = 0; i < snapshot.events.size(); ++i) {
        snapshot.events[i].instance_index = FindEventRegistrationIndex(event_types[i].get());
    }

    std::sort(snapshot.events.begin(), snapshot.events.end(),
              [](const EventSnapshot& lhs, const EventSnapshot& rhs) {
                  return std::tie(lhs.time, lhs.fifo_order) < std::tie(rhs.time, rhs.fifo_order);
              });
    return snapshot;
}

bool CoreTiming::RestoreState(const TimingStateSnapshot& snapshot,
                              std::string* out_missing_event) {
    std::vector<std::shared_ptr<EventType>> resolved_types;
    resolved_types.reserve(snapshot.events.size());
    for (const auto& evt : snapshot.events) {
        auto event_type = FindEventType(evt.name, evt.instance_index);
        if (!event_type) {
            if (out_missing_event != nullptr) {
                *out_missing_event = evt.name;
            }
            return false;
        }
        resolved_types.push_back(std::move(event_type));
    }

    heap_t new_queue;
    for (std::size_t i = 0; i < snapshot.events.size(); ++i) {
        const auto& evt = snapshot.events[i];
        auto h = new_queue.emplace(
            Event{evt.time, evt.fifo_order, resolved_types[i], evt.reschedule_time});
        (*h).handle = h;
    }

    {
        std::scoped_lock lock{advance_lock, basic_lock};
        std::swap(event_queue, new_queue);
        cpu_ticks = snapshot.cpu_ticks;
        downcount = snapshot.downcount;
        global_timer = snapshot.global_timer;
        event_fifo_id = snapshot.event_fifo_id;
        pause_end_time.store(snapshot.pause_end_time, std::memory_order_relaxed);
    }
    event.Set();
    return true;
}

void CoreTiming::Reset() {
    paused = true;
    if (timer_thread.joinable()) {
        timer_thread.request_stop();
    }
    pause_event.Set();
    event.Set();
    if (timer_thread.joinable()) {
        timer_thread.join();
    }
    has_started = false;
}

std::chrono::nanoseconds CoreTiming::GetGlobalTimeNs() const noexcept {
    return is_multicore
        ? Common::g_wall_clock.GetTimeNS()
        : std::chrono::nanoseconds{
              Common::WallClock::CPUTickToNS(cpu_ticks.load(std::memory_order_relaxed))};
}

std::chrono::microseconds CoreTiming::GetGlobalTimeUs() const noexcept {
    return is_multicore
        ? Common::g_wall_clock.GetTimeUS()
        : std::chrono::microseconds{
              Common::WallClock::CPUTickToUS(cpu_ticks.load(std::memory_order_relaxed))};
}

#ifdef _WIN32
void CoreTiming::SetTimerResolutionNs(std::chrono::nanoseconds ns) {
    timer_resolution_ns = ns.count();
}
#endif

}
