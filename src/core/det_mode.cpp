// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "common/scope_exit.h"
#include "common/settings.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/debugger/det_log.h"
#include "core/det_mode.h"
#include "core/hle/kernel/kernel.h"
#include "video_core/host1x/host1x.h"
#include "video_core/host1x/syncpoint_manager.h"

namespace Core::Det {

std::optional<s64> WallSeconds(Core::System& system) {
    if (!ModeActive() && !ModeEligible()) {
        return std::nullopt;
    }
    constexpr s64 Epoch = 1767225600;
    const s64 offset =
        Settings::values.custom_rtc_enabled ? Settings::values.custom_rtc_offset.GetValue() : 0;
    return Epoch + offset + system.CoreTiming().GetGlobalTimeNs().count() / 1'000'000'000;
}

namespace {

using Clock = std::chrono::steady_clock;

bool ReadRequested() {
    const char* text = std::getenv("EDEN_NX2_DETERMINISTIC");
    return text != nullptr && *text != '\0' && std::strcmp(text, "0") != 0;
}

long long ReadEnvInRange(const char* name, long long fallback, long long low, long long high) {
    const char* text = std::getenv(name);
    if (text == nullptr || *text == '\0') {
        return fallback;
    }
    char* end = nullptr;
    const long long value = std::strtoll(text, &end, 10);
    if (end == text) {
        return fallback;
    }
    return std::clamp(value, low, high);
}

std::chrono::milliseconds ReadStallTimeout() {
    return std::chrono::milliseconds{
        ReadEnvInRange("EDEN_NX2_DETERMINISTIC_STALL_MS", 5000, 1, 3'600'000)};
}

std::chrono::nanoseconds ReadReplyLatency() {
    return std::chrono::microseconds{
        ReadEnvInRange("EDEN_NX2_DETERMINISTIC_REPLY_US", 0, 0, 10'000'000)};
}

struct Record {
    const void* request;
    u64 thread_id;
    u64 seq;
    s64 base_due_ns;
    s64 due_ns;
    Clock::time_point queued;
    std::function<void()> apply;
    bool ready;
    bool resolved;
    bool stalled;
    std::string service{};
    u32 command = 0;
    const char* server = nullptr;
    u8 stage = 0;
    Clock::time_point stage_time{};
    std::vector<std::function<void()>> writes{};
};

void RunWrites(std::vector<std::function<void()>>& writes) {
    for (auto& write : writes) {
        write();
    }
    writes.clear();
}

struct Tracker {
    std::mutex mutex;
    std::condition_variable answered;
    std::vector<Record> records;
    std::atomic<u32> in_flight{};
    u64 next_seq = 0;
    std::shared_ptr<Core::Timing::EventType> reply_event;
    u64 held_seq = 0;
    Clock::time_point hold_start{};
    const std::chrono::milliseconds stall_timeout = ReadStallTimeout();
    const std::chrono::nanoseconds reply_latency = ReadReplyLatency();

    u64 waits = 0;
    u64 wait_us = 0;
    u64 stalls = 0;
    u64 reported_waits = 0;
    u64 reported_wait_us = 0;
    Clock::time_point last_report{};
};

Tracker& GetTracker() {
    static Tracker tracker;
    return tracker;
}

void CountStall() {
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    ++tracker.stalls;
}

void MarkStalledLocked(Tracker& tracker, Record& record) {
    record.stalled = true;
    tracker.in_flight.fetch_sub(1, std::memory_order_relaxed);
    if (tracker.stalls++ < 32) {
        static constexpr const char* Stages[] = {"still queued", "in its handler",
                                                 "handler returned without a reply"};
        LOG_ERROR(Core,
                  "Deterministic mode: request from thread {} ({} command {}, served by "
                  "{}, {}) unanswered after {} ms, guest time runs on (no longer "
                  "deterministic from here)",
                  record.thread_id, record.service.empty() ? "-" : record.service,
                  record.command, record.server != nullptr ? record.server : "-",
                  Stages[record.stage], tracker.stall_timeout.count());
    }
}

std::chrono::microseconds ReadPublishPeriod() {
    return std::chrono::microseconds{
        ReadEnvInRange("EDEN_NX2_DETERMINISTIC_GPU_US", 500, 50, 1'000'000)};
}

std::atomic<bool> g_replies_held{false};
std::atomic<bool> g_gpu_stopped{false};
std::atomic<u64> g_thread_seeds{0};
std::mutex g_deferred_mutex;
std::vector<std::function<void()>> g_deferred;
std::mutex g_boundary_mutex;
std::vector<std::function<void()>> g_boundary_deferred;

thread_local bool t_cpu_thread = false;
thread_local std::string t_host_wait_note;
thread_local const char* t_thread_tag = nullptr;
std::atomic<u64> g_cpu_heartbeat{};
std::atomic<u64> g_host_wakes{};
std::atomic<Core::System*> g_system{};

using Syncpoints = Tegra::Host1x::SyncpointManager;

struct GpuGate {
    std::mutex mutex;
    std::condition_variable cv;
    bool open = false;
    bool pending = false;
    u64 window = 0;
    u64 quiesced = 0;
    u64 quiesced_pops = 0;
    std::atomic<u64> pushes{};
    std::atomic<u64> pops{};
    std::atomic<u64> resumes{};
    const std::chrono::microseconds period = ReadPublishPeriod();

    std::array<u32, Syncpoints::NUM_MAX_SYNCPOINTS> published{};
    u64 carried_work = 0;
    u64 host_wait_busy = 0;
    u64 traced_windows = 0;
    std::shared_ptr<Core::Timing::EventType> publish_event;

    u64 windows = 0;
    u64 busy_windows = 0;
    u64 window_us = 0;
    u64 timeouts = 0;
    u64 rescues = 0;
    u64 reported_windows = 0;
    u64 reported_busy = 0;
    u64 reported_window_us = 0;
    Clock::time_point last_report{};
};

GpuGate& GetGate() {
    static GpuGate gate;
    return gate;
}

}

extern const bool g_mode_requested = ReadRequested();
std::atomic<bool> g_mode_active{false};
std::atomic<bool> g_gpu_gate{false};

bool ModeEligible() {
    return g_mode_requested && !Settings::values.use_multi_core.GetValue() &&
           Settings::values.renderer_backend.GetValue() == Settings::RendererBackend::Vulkan;
}

void ActivateMode(bool multicore) {
    const bool vulkan =
        Settings::values.renderer_backend.GetValue() == Settings::RendererBackend::Vulkan;
    const bool active = g_mode_requested && !multicore && vulkan;
    g_mode_active.store(active, std::memory_order_relaxed);
    if (!active) {
        g_gpu_gate.store(false, std::memory_order_release);
    }
    BeginLogRun(active);
    if (g_mode_requested && multicore) {
        LOG_WARNING(Core, "EDEN_NX2_DETERMINISTIC needs single-core mode (--singlecore); ignored");
    } else if (g_mode_requested && !vulkan) {
        LOG_WARNING(Core, "EDEN_NX2_DETERMINISTIC needs the Vulkan renderer; ignored");
    } else if (active) {
        LOG_INFO(Core, "Deterministic mode on (host request stall timeout {} ms)",
                 GetTracker().stall_timeout.count());
    }
}

void Shutdown() {
    if (!g_mode_requested) {
        return;
    }
    g_gpu_gate.store(false, std::memory_order_release);
    g_mode_active.store(false, std::memory_order_relaxed);
    g_system.store(nullptr, std::memory_order_release);
    std::vector<Record> dropped;
    {
        Tracker& tracker = GetTracker();
        std::scoped_lock lk{tracker.mutex};
        dropped = std::move(tracker.records);
        tracker.records.clear();
        tracker.in_flight.store(0, std::memory_order_relaxed);
        tracker.next_seq = 0;
        tracker.reply_event.reset();
        tracker.held_seq = 0;
        tracker.hold_start = {};
        tracker.waits = 0;
        tracker.wait_us = 0;
        tracker.stalls = 0;
        tracker.reported_waits = 0;
        tracker.reported_wait_us = 0;
        tracker.last_report = {};
    }
    g_replies_held.store(false, std::memory_order_relaxed);
    {
        GpuGate& gate = GetGate();
        std::scoped_lock lk{gate.mutex};
        gate.open = false;
        gate.pending = false;
        gate.window = 0;
        gate.quiesced = 0;
        gate.quiesced_pops = 0;
        gate.pushes.store(0, std::memory_order_relaxed);
        gate.pops.store(0, std::memory_order_relaxed);
        gate.resumes.store(0, std::memory_order_relaxed);
        gate.published.fill(0);
        gate.carried_work = 0;
        gate.traced_windows = 0;
        gate.host_wait_busy = 0;
        gate.publish_event.reset();
        gate.windows = 0;
        gate.busy_windows = 0;
        gate.window_us = 0;
        gate.timeouts = 0;
        gate.rescues = 0;
        gate.reported_windows = 0;
        gate.reported_busy = 0;
        gate.reported_window_us = 0;
        gate.last_report = {};
    }
    g_gpu_stopped.store(false, std::memory_order_release);
    g_thread_seeds.store(0, std::memory_order_relaxed);
    {
        std::scoped_lock lk{g_deferred_mutex};
        g_deferred.clear();
    }
    {
        std::scoped_lock lk{g_boundary_mutex};
        g_boundary_deferred.clear();
    }
    if (!dropped.empty()) {
        LOG_INFO(Core, "Deterministic mode: {} host requests dropped at shutdown", dropped.size());
    }
}

void DeferToCpuThread(std::function<void()>&& task) {
    std::scoped_lock lk{g_deferred_mutex};
    g_deferred.push_back(std::move(task));
}

void DeferToBoundary(std::function<void()>&& task) {
    std::scoped_lock lk{g_boundary_mutex};
    g_boundary_deferred.push_back(std::move(task));
}

namespace {
thread_local std::optional<Clock::time_point> t_boundary_deadline;

void RunBoundaryDeferred(std::optional<Clock::time_point> deadline) {
    const auto outer = t_boundary_deadline;
    if (outer.has_value() && deadline.has_value()) {
        t_boundary_deadline = std::min(*outer, *deadline);
    } else if (deadline.has_value()) {
        t_boundary_deadline = deadline;
    }
    SCOPE_EXIT {
        t_boundary_deadline = outer;
    };
    while (true) {
        std::vector<std::function<void()>> tasks;
        {
            std::scoped_lock lk{g_boundary_mutex};
            if (g_boundary_deferred.empty()) {
                return;
            }
            tasks.swap(g_boundary_deferred);
        }
        for (auto& task : tasks) {
            task();
        }
    }
}
}

std::optional<std::chrono::steady_clock::time_point> BoundaryDeadline() {
    return t_boundary_deadline;
}

void NoteBoundaryStall() {
    CountStall();
}

void RunDeferred() {
    RunBoundaryDeferred(std::nullopt);
    std::vector<std::function<void()>> tasks;
    {
        std::scoped_lock lk{g_deferred_mutex};
        tasks.swap(g_deferred);
    }
    for (auto& task : tasks) {
        task();
    }
}

u64 NextThreadSeed() {
    return g_thread_seeds.fetch_add(1, std::memory_order_relaxed) + 1;
}

bool HostRequestQueued(const void* request, u64 client_thread_id) {
    Tracker& tracker = GetTracker();
    Core::System* const system = g_system.load(std::memory_order_acquire);
    if (system == nullptr || !tracker.reply_event || !t_cpu_thread) {
        return false;
    }
    const s64 now = system->CoreTiming().GetGlobalTimeNs().count();
    const s64 due = now + tracker.reply_latency.count();
    u64 seq = 0;
    bool held_now = false;
    {
        std::scoped_lock lk{tracker.mutex};
        const auto queued = Clock::now();
        tracker.records.push_back({request, client_thread_id, ++tracker.next_seq, due, due, queued,
                                   {}, false, false, false, {}, 0, nullptr, 0, queued, {}});
        tracker.in_flight.fetch_add(1, std::memory_order_relaxed);
        if (due <= now && !g_replies_held.load(std::memory_order_relaxed)) {
            tracker.held_seq = tracker.next_seq;
            tracker.hold_start = queued;
            g_replies_held.store(true, std::memory_order_relaxed);
        }
        seq = tracker.next_seq;
        held_now = g_replies_held.load(std::memory_order_relaxed);
    }
    if (g_slices_requested) {
        OnSched(*system, fmt::format("hreq seq={} t={} held={}", seq, client_thread_id,
                                     held_now ? 1 : 0));
    }
    system->CoreTiming().ScheduleEvent(std::chrono::nanoseconds{due}, tracker.reply_event, true);
    return true;
}

bool HostReplyReady(const void* request, std::function<void()>&& apply) {
    Tracker& tracker = GetTracker();
    u64 ready_seq = 0;
    std::string ready_what;
    {
        std::unique_lock lk{tracker.mutex};
        const auto it = std::find_if(tracker.records.begin(), tracker.records.end(),
                                     [request](const Record& r) {
                                         return r.request == request && !r.ready;
                                     });
        if (it == tracker.records.end()) {
            return false;
        }
        if (!it->stalled && g_replies_held.load(std::memory_order_relaxed) &&
            tracker.held_seq == it->seq &&
            Clock::now() >= tracker.hold_start + tracker.stall_timeout) {
            ++tracker.stalls;
        }
        if (it->stalled) {
            auto writes = std::move(it->writes);
            tracker.records.erase(it);
            lk.unlock();
            RunWrites(writes);
            return false;
        }
        it->apply = std::move(apply);
        it->ready = true;
        ready_seq = it->seq;
        ready_what = fmt::format("{}:{}", it->service.empty() ? "-" : it->service, it->command);
    }
    tracker.answered.notify_all();
    if (g_slices_requested) {
        if (Core::System* const system = g_system.load(std::memory_order_acquire)) {
            OnSched(*system, fmt::format("hready seq={} {}", ready_seq, ready_what));
        }
    }
    return true;
}

void HostRequestDone(const void* request) {
    Tracker& tracker = GetTracker();
    std::vector<std::function<void()>> writes;
    {
        std::scoped_lock lk{tracker.mutex};
        const auto it = std::find_if(tracker.records.begin(), tracker.records.end(),
                                     [request](const Record& r) {
                                         return r.request == request && !r.ready;
                                     });
        if (it == tracker.records.end()) {
            return;
        }
        if (!it->stalled) {
            tracker.in_flight.fetch_sub(1, std::memory_order_relaxed);
        }
        writes = std::move(it->writes);
        tracker.records.erase(it);
    }
    RunWrites(writes);
    tracker.answered.notify_all();
}

u32 HostRequestsInFlight() {
    return GetTracker().in_flight.load(std::memory_order_acquire);
}

bool HostRequestsUnresolved() {
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    return std::any_of(tracker.records.begin(), tracker.records.end(),
                       [](const Record& r) { return !r.resolved && !r.stalled; });
}

namespace {
thread_local u64 t_current_client = 0;
}

void SetCurrentHostClient(u64 client_thread_id, const char* service, u32 command) {
    const u64 client = client_thread_id != 0 ? client_thread_id : t_current_client;
    t_current_client = client_thread_id;
    if (!ModeActive() || client == 0) {
        return;
    }
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    const auto it = std::find_if(tracker.records.begin(), tracker.records.end(),
                                 [client](const Record& r) {
                                     return r.thread_id == client && !r.ready && !r.stalled;
                                 });
    if (it == tracker.records.end()) {
        return;
    }
    if (client_thread_id != 0) {
        it->service = service != nullptr ? service : "?";
        it->command = command;
        it->server = t_thread_tag;
        it->stage = 1;
    } else {
        it->stage = 2;
    }
    it->stage_time = Clock::now();
}

std::optional<s64> CurrentRequestTimeNs() {
    if (!ModeActive() || t_current_client == 0) {
        return std::nullopt;
    }
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    const auto it = std::find_if(tracker.records.begin(), tracker.records.end(), [](const Record& r) {
        return r.thread_id == t_current_client && !r.ready && !r.stalled;
    });
    if (it == tracker.records.end()) {
        return std::nullopt;
    }
    return it->base_due_ns;
}

bool DeferReplyWrite(std::function<void()>&& write) {
    if (!ModeActive() || t_current_client == 0) {
        return false;
    }
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    const auto it = std::find_if(tracker.records.begin(), tracker.records.end(), [](const Record& r) {
        return r.thread_id == t_current_client && !r.ready;
    });
    if (it == tracker.records.end()) {
        return false;
    }
    it->writes.push_back(std::move(write));
    return true;
}

bool PaceCurrentReply(s64& next_free_ns, s64 delay_ns) {
    if (!ModeActive() || t_current_client == 0) {
        return false;
    }
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    const auto it = std::find_if(tracker.records.begin(), tracker.records.end(), [](const Record& r) {
        return r.thread_id == t_current_client && !r.ready && !r.stalled;
    });
    if (it == tracker.records.end()) {
        return false;
    }
    it->due_ns = std::max(it->due_ns, next_free_ns);
    next_free_ns = it->due_ns + delay_ns;
    return true;
}

namespace {

bool GpuWindowUntil(Core::System& system, const char* site,
                    std::optional<Clock::time_point> deadline);

void ApplyDueReplies(Core::System& system) {
    Tracker& tracker = GetTracker();
    std::unique_lock lk{tracker.mutex};
    bool held = false;
    u64 hold_seq = 0;
    while (true) {
        const s64 now = system.CoreTiming().GetGlobalTimeNs().count();
        Record* next = nullptr;
        const auto key = [](const Record& r) { return r.resolved ? r.due_ns : r.base_due_ns; };
        for (Record& r : tracker.records) {
            if (r.stalled || key(r) > now) {
                continue;
            }
            if (next == nullptr || key(r) < key(*next) ||
                (key(r) == key(*next) && r.seq < next->seq)) {
                next = &r;
            }
        }
        if (next == nullptr) {
            break;
        }
        if (!next->resolved && !next->ready) {
            held = true;
            if (tracker.held_seq != next->seq) {
                tracker.held_seq = next->seq;
                tracker.hold_start = Clock::now();
            }
            if (g_slices_requested) {
                hold_seq = next->seq;
            }
            break;
        }
        if (!next->resolved) {
            next->resolved = true;
            if (next->due_ns > now) {
                const std::chrono::nanoseconds due{next->due_ns};
                const auto event = tracker.reply_event;
                lk.unlock();
                system.CoreTiming().ScheduleEvent(due, event, true);
                lk.lock();
                continue;
            }
        }
        auto apply = std::move(next->apply);
        auto writes = std::move(next->writes);
        const u64 applied_seq = next->seq;
        const u64 applied_thread = next->thread_id;
        tracker.records.erase(tracker.records.begin() + (next - tracker.records.data()));
        tracker.in_flight.fetch_sub(1, std::memory_order_relaxed);
        g_host_wakes.fetch_add(1, std::memory_order_release);
        lk.unlock();
        if (g_slices_requested) {
            OnSched(system, fmt::format("happly seq={} t={}", applied_seq, applied_thread));
        }
        RunWrites(writes);
        if (apply) {
            apply();
        }
        apply = nullptr;
        lk.lock();
    }
    g_replies_held.store(held, std::memory_order_relaxed);
    if (hold_seq != 0) {
        lk.unlock();
        OnSched(system, fmt::format("hhold seq={}", hold_seq));
    }
}

}

bool RepliesHeld() {
    return g_replies_held.load(std::memory_order_relaxed);
}

void ServiceHeldReplies(Core::System& system) {
    if (!g_replies_held.load(std::memory_order_relaxed)) {
        return;
    }
    constexpr auto Long = std::chrono::milliseconds{20};
    Tracker& tracker = GetTracker();
    const auto start = Clock::now();
    {
        std::unique_lock lk{tracker.mutex};
        const s64 now = system.CoreTiming().GetGlobalTimeNs().count();
        Record* held = nullptr;
        for (Record& r : tracker.records) {
            if (!r.stalled && !r.resolved && r.base_due_ns <= now &&
                (held == nullptr || r.base_due_ns < held->base_due_ns ||
                 (r.base_due_ns == held->base_due_ns && r.seq < held->seq))) {
                held = &r;
            }
        }
        if (held != nullptr && tracker.held_seq != held->seq) {
            tracker.held_seq = held->seq;
            tracker.hold_start = start;
        }
        if (held != nullptr && !held->ready) {
            const auto waited = start - tracker.hold_start;
            if (waited >= tracker.stall_timeout) {
                MarkStalledLocked(tracker, *held);
            } else {
                if (waited >= Long) {
                    if (Core::Det::Enabled()) {
                        t_host_wait_note = fmt::format(
                            "req={}:{} t={} stage={} waited_ms={}",
                            held->service.empty() ? "-" : held->service, held->command,
                            held->thread_id, held->stage,
                            std::chrono::duration_cast<std::chrono::milliseconds>(waited).count());
                    }
                    const auto deadline = tracker.hold_start + tracker.stall_timeout;
                    lk.unlock();
                    GpuWindowUntil(system, "host-wait", deadline);
                    lk.lock();
                }
                tracker.answered.wait_for(lk, std::chrono::microseconds{100});
            }
        }
        const auto end = Clock::now();
        ++tracker.waits;
        tracker.wait_us += static_cast<u64>(
            std::chrono::duration_cast<std::chrono::microseconds>(end - start).count());
        if (end - tracker.last_report >= std::chrono::seconds{10}) {
            tracker.last_report = end;
            LOG_INFO(Core,
                     "Deterministic mode: waited on host replies {} times for {} ms since the last "
                     "report ({} in flight, {} stalled in total)",
                     tracker.waits - tracker.reported_waits,
                     (tracker.wait_us - tracker.reported_wait_us) / 1000,
                     tracker.in_flight.load(std::memory_order_relaxed), tracker.stalls);
            tracker.reported_waits = tracker.waits;
            tracker.reported_wait_us = tracker.wait_us;
        }
    }
}

void ApplyHostReplies(Core::System& system) {
    ApplyDueReplies(system);
}

std::string DescribeHostRequests(Core::System& system) {
    Tracker& tracker = GetTracker();
    const s64 now = system.CoreTiming().GetGlobalTimeNs().count();
    std::scoped_lock lk{tracker.mutex};
    std::string text = fmt::format("now={} held={} in_flight={} records={}", now,
                                   g_replies_held.load(std::memory_order_relaxed) ? 1 : 0,
                                   tracker.in_flight.load(std::memory_order_relaxed),
                                   tracker.records.size());
    const auto now_host = Clock::now();
    const auto ms = [](Clock::duration d) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
    };
    for (const Record& r : tracker.records) {
        static constexpr const char* Stages[] = {"queued", "in-handler", "handler-returned"};
        text += fmt::format(" [seq={} t={} base={} due={} ready={} resolved={} stalled={} age_ms={} "
                            "{} {}:{} on {} for {} ms]",
                            r.seq, r.thread_id, r.base_due_ns, r.due_ns, r.ready ? 1 : 0,
                            r.resolved ? 1 : 0, r.stalled ? 1 : 0, ms(now_host - r.queued),
                            Stages[r.stage], r.service.empty() ? "-" : r.service, r.command,
                            r.server != nullptr ? r.server : "-", ms(now_host - r.stage_time));
    }
    return text;
}

WaitStats GetWaitStats() {
    Tracker& tracker = GetTracker();
    std::scoped_lock lk{tracker.mutex};
    return {tracker.waits, tracker.wait_us, tracker.stalls};
}

void MarkCpuThread(Core::System& system) {
    t_cpu_thread = true;
    g_system.store(&system, std::memory_order_release);
    const bool active = ModeActive();
    system.CoreTiming().SetExactCycles(active);
    if (!active) {
        return;
    }
    GetTracker().reply_event = Core::Timing::CreateEvent(
        "det:HostReply",
        [&system](s64, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
            ApplyDueReplies(system);
            return std::nullopt;
        });
    GpuGate& gate = GetGate();
    gate.publish_event = Core::Timing::CreateEvent(
        "det:GpuPublish",
        [&system](s64, std::chrono::nanoseconds) -> std::optional<std::chrono::nanoseconds> {
            if (!HostRequestsUnresolved()) {
                GpuWindow(system, "publish");
            }
            return std::nullopt;
        });
    system.CoreTiming().ScheduleLoopingEvent(gate.period, gate.period, gate.publish_event);
    g_gpu_gate.store(true, std::memory_order_release);
    LOG_INFO(Core, "Deterministic mode: the GPU runs in windows, at least every {} us of guest time",
             gate.period.count());
}

bool OnCpuThread() {
    return t_cpu_thread;
}

void CpuHeartbeat() {
    g_cpu_heartbeat.store(g_cpu_heartbeat.load(std::memory_order_relaxed) + 1,
                          std::memory_order_relaxed);
}

void SetThreadTag(const char* tag) {
    t_thread_tag = tag;
}

u64 HostWakeCount() {
    return g_host_wakes.load(std::memory_order_acquire);
}

void NoteHostSchedule(const std::string& name, s64 at_ns) {
    if (!Core::Det::Enabled()) {
        return;
    }
    if (Core::System* const system = g_system.load(std::memory_order_acquire)) {
        OnHostSchedule(*system, name, at_ns, t_thread_tag != nullptr ? t_thread_tag : "host");
    }
}

void OnHostInterrupt(std::size_t core) {
    g_host_wakes.fetch_add(1, std::memory_order_release);
    if (Core::System* const system = g_system.load(std::memory_order_acquire)) {
        OnHostWake(*system, core, t_thread_tag != nullptr ? t_thread_tag : "host");
    }
}

namespace {
void PublishWindow(Core::System& system, GpuGate& gate, const char* site, u64 work,
                   bool pending) {
    work += std::exchange(gate.carried_work, 0);
    if (!Core::Det::Enabled()) {
        return;
    }
    const auto& syncpoints = system.Host1x().GetSyncpointManager();
    std::vector<std::pair<u32, u32>> changed;
    for (u32 id = 0; id < Syncpoints::NUM_MAX_SYNCPOINTS; ++id) {
        const u32 value = syncpoints.GetGuestSyncpointValue(id);
        if (value != gate.published[id]) {
            gate.published[id] = value;
            changed.emplace_back(id, value);
        }
    }
    if (work != 0 || !changed.empty()) {
        ++gate.traced_windows;
    }
    OnGpuPublish(system, gate.traced_windows, site, work, changed, pending);
}
}

bool GpuWindow(Core::System& system, const char* site) {
    return GpuWindowUntil(system, site, std::nullopt);
}

namespace {
bool GpuWindowUntil(Core::System& system, const char* site,
                    std::optional<Clock::time_point> deadline) {
    if (!GpuGateArmed() || !t_cpu_thread || g_gpu_stopped.load(std::memory_order_acquire)) {
        return false;
    }
    GpuGate& gate = GetGate();
    auto& kernel = system.Kernel();
    const bool phantom = kernel.IsPhantomModeForSingleCore();
    if (phantom) {
        kernel.SetIsPhantomModeForSingleCore(false);
    }
    SCOPE_EXIT {
        if (phantom) {
            kernel.SetIsPhantomModeForSingleCore(true);
        }
    };
    const auto start = Clock::now();
    const u64 pops_before = gate.pops.load(std::memory_order_relaxed);
    const u64 resumes_before = gate.resumes.load(std::memory_order_relaxed);
    u64 window = 0;
    bool timed_out = false;
    bool pending = false;
    u64 timeouts = 0;
    const bool host_timed = std::strcmp(site, "host-wait") == 0;
    const auto limit = deadline.value_or(start + GetTracker().stall_timeout);
    {
        std::unique_lock lk{gate.mutex};
        if (!gate.open && !gate.pending &&
            gate.pushes.load(std::memory_order_acquire) == gate.quiesced_pops) {
            if (host_timed || gate.carried_work == 0) {
                lk.unlock();
                RunBoundaryDeferred(limit);
                return false;
            }
            lk.unlock();
            RunBoundaryDeferred(limit);
            PublishWindow(system, gate, site, 0, false);
            return false;
        }
        if (!gate.open) {
            gate.open = true;
            ++gate.window;
        }
        window = gate.window;
        gate.cv.notify_all();
        while (gate.quiesced < window) {
            gate.cv.wait_for(lk, std::chrono::milliseconds{1});
            if (gate.quiesced >= window || g_gpu_stopped.load(std::memory_order_acquire)) {
                break;
            }
            if (Clock::now() >= limit) {
                timed_out = !deadline.has_value();
                break;
            }
        }
        pending = gate.pending;
        const auto now = Clock::now();
        const u64 work = gate.pops.load(std::memory_order_relaxed) - pops_before +
                         gate.resumes.load(std::memory_order_relaxed) - resumes_before;
        ++gate.windows;
        gate.busy_windows += work != 0 ? 1 : 0;
        gate.window_us += static_cast<u64>(
            std::chrono::duration_cast<std::chrono::microseconds>(now - start).count());
        if (timed_out) {
            ++gate.timeouts;
        }
        timeouts = gate.timeouts;
        if (now - gate.last_report >= std::chrono::seconds{10}) {
            gate.last_report = now;
            LOG_INFO(Core,
                     "Deterministic mode: {} GPU windows ({} ran work) for {} ms since the last "
                     "report; {} timed out, {} opened by the GPU thread, {} host-wait windows ran "
                     "work in total",
                     gate.windows - gate.reported_windows, gate.busy_windows - gate.reported_busy,
                     (gate.window_us - gate.reported_window_us) / 1000, gate.timeouts,
                     gate.rescues, gate.host_wait_busy);
            gate.reported_windows = gate.windows;
            gate.reported_busy = gate.busy_windows;
            gate.reported_window_us = gate.window_us;
        }
    }
    if (!timed_out && !g_gpu_stopped.load(std::memory_order_acquire)) {
        RunBoundaryDeferred(limit);
    }
    if (timed_out) {
        CountStall();
        if (timeouts <= 32) {
            LOG_ERROR(Core,
                      "Deterministic mode: GPU window at {} unfinished after {} ms, guest code "
                      "runs on while the GPU works (no longer deterministic from here)",
                      site, GetTracker().stall_timeout.count());
        }
    }
    const u64 work = gate.pops.load(std::memory_order_relaxed) - pops_before +
                     gate.resumes.load(std::memory_order_relaxed) - resumes_before;
    if (host_timed) {
        gate.carried_work += work;
        if (work != 0) {
            ++gate.host_wait_busy;
            if (Core::Det::Enabled()) {
                const auto& syncpoints = system.Host1x().GetSyncpointManager();
                std::string text = fmt::format("gpuwin work={} {} sp=", work, t_host_wait_note);
                bool first = true;
                for (u32 id = 0; id < Syncpoints::NUM_MAX_SYNCPOINTS; ++id) {
                    const u32 value = syncpoints.GetGuestSyncpointValue(id);
                    if (value != gate.published[id]) {
                        text += fmt::format("{}{}:{:x}", first ? "" : ",", id, value);
                        first = false;
                    }
                }
                OnHostGpuWindow(system, std::move(text));
            }
        }
    } else {
        PublishWindow(system, gate, site, work, pending);
    }
    return work != 0;
}
}

void GpuNotePush() {
    if (g_mode_requested) {
        GetGate().pushes.fetch_add(1, std::memory_order_release);
    }
}

void GpuNotePop() {
    if (g_mode_requested) {
        GetGate().pops.fetch_add(1, std::memory_order_relaxed);
    }
}

void GpuNoteResume() {
    if (g_mode_requested) {
        GetGate().resumes.fetch_add(1, std::memory_order_relaxed);
    }
}

bool GpuGateEnter(const std::stop_token& stop) {
    if (!GpuGateArmed()) {
        return !stop.stop_requested();
    }
    GpuGate& gate = GetGate();
    const auto timeout = GetTracker().stall_timeout;
    std::unique_lock lk{gate.mutex};
    u64 beat = g_cpu_heartbeat.load(std::memory_order_relaxed);
    auto since = Clock::now();
    while (!gate.open) {
        if (stop.stop_requested()) {
            return false;
        }
        gate.cv.wait_for(lk, std::chrono::milliseconds{1});
        if (gate.open) {
            break;
        }
        const auto now = Clock::now();
        const u64 now_beat = g_cpu_heartbeat.load(std::memory_order_relaxed);
        const bool work = gate.pending || gate.pushes.load(std::memory_order_acquire) !=
                                              gate.pops.load(std::memory_order_relaxed);
        if (now_beat != beat || !work) {
            beat = now_beat;
            since = now;
            continue;
        }
        if (now - since < timeout) {
            continue;
        }
        gate.open = true;
        ++gate.window;
        if (gate.rescues++ < 32) {
            LOG_ERROR(Core,
                      "Deterministic mode: the CPU thread waited {} ms with the GPU gate closed "
                      "and GPU work queued; the GPU runs on its own (no longer deterministic "
                      "from here)",
                      timeout.count());
        }
        lk.unlock();
        CountStall();
        return true;
    }
    return true;
}

void GpuQuiescent(bool pending_channels) {
    GpuGate& gate = GetGate();
    {
        std::scoped_lock lk{gate.mutex};
        const u64 pops = gate.pops.load(std::memory_order_relaxed);
        gate.quiesced_pops = pops;
        gate.pending = pending_channels || gate.pushes.load(std::memory_order_acquire) != pops;
        gate.quiesced = gate.window;
        gate.open = false;
    }
    gate.cv.notify_all();
}

void GpuThreadStopped() {
    if (!g_mode_requested) {
        return;
    }
    g_gpu_stopped.store(true, std::memory_order_release);
    GpuGate& gate = GetGate();
    std::scoped_lock lk{gate.mutex};
    gate.cv.notify_all();
}

}
