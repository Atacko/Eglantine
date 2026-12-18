// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>
#include <numeric>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "common/common_types.h"
#include "video_core/gpu_split.h"
#include "common/logging.h"
#include "common/cpu_features.h"

namespace VideoCommon::Nx2Profile {

enum class Zone : u32 {
    Other,
    Idle,
    PendingSleep,
    ResumePending,
    Push,
    Tick,
    Run,
    FlushInvalidate,
    Macro,
    Draw,
    Clear,
    Compute,
    FlushWork,
    PipelineLookup,
    Configure,
    SyncDescriptors,
    ReadHandles,
    FillImageViews,
    TextureBuffers,
    UpdateBuffers,
    DescriptorAcquire,
    BindStageBuffers,
    PushDescriptors,
    RenderTargets,
    ConfigureDraw,
    DynamicState,
    DrawRecord,
    TextureUpload,
    Fence,
    FenceSkipped,
    Method,
    SplitDrain,
    SplitWait,
    SignalOrdering,
    ListCopyWait,
    BindUniformBank,
    BindUniformStream,
    BindUniformCached,
    BindStorage,
    BackReplay,
    BackIdleHook,
    StateRun,
    UpdateIndex,
    UpdateVertex,
    UpdateStorage,
    UpdateTexture,
    Count,
};

inline constexpr std::array<const char*, static_cast<size_t>(Zone::Count)> zone_names{
    "other",         "idle",          "pending sleep",  "resume pending", "push",
    "tick",          "run",           "flush/inval",    "macro",          "draw",
    "clear",         "compute",       "flush work",     "pipeline lookup", "configure",
    "sync descriptors", "read handles", "fill image views", "texture buffers", "update buffers",
    "descriptor acquire", "bind stage buffers", "push descriptors", "render targets",
    "configure draw", "dynamic state", "draw record", "texture upload", "fence",
    "fence skipped", "method", "split drain", "split wait", "signal ordering",
    "list copy wait",
    "bind uniform bank", "bind uniform stream", "bind uniform cached", "bind storage",
    "back replay", "back idle hook", "state run", "update index", "update vertex",
    "update storage", "update texture",
};

inline const char* const g_profile_env = std::getenv("EDEN_NX2_GPU_PROFILE");
inline std::atomic<bool> g_enabled{g_profile_env != nullptr};
inline std::atomic<u64> g_window_ns{10'000'000'000ULL};

inline bool Enabled() {
    return g_enabled.load(std::memory_order_relaxed);
}

inline bool FastPathsDisabled() {
    static const bool disabled = [] {
        if (g_profile_env == nullptr) {
            return false;
        }
        const std::string_view value{g_profile_env};
        return value == "1" || value == "full";
    }();
    return disabled;
}

inline bool LightProfile() {
    return Enabled() && !FastPathsDisabled();
}

inline std::atomic<u32> g_generation{0};

inline void SetEnabled(bool enabled) {
    g_generation.fetch_add(1, std::memory_order_relaxed);
    g_enabled.store(enabled, std::memory_order_relaxed);
}

struct Snapshot {
    std::string thread;
    u64 when_ns{};
    u64 window_ns{};
    struct ZoneStat {
        const char* name;
        double ms;
        double calls;
    };
    std::vector<ZoneStat> zones;
    std::vector<std::pair<const char*, double>> counters;
};

inline std::mutex& SnapshotMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::map<std::string, Snapshot>& Snapshots() {
    static std::map<std::string, Snapshot> snapshots;
    return snapshots;
}

inline u64 Now() {
    return static_cast<u64>(Common::g_wall_clock.GetTimeNS().count());
}

struct MacroCounts {
    u64 calls;
    u64 writes;
    u64 same_value;
    u64 ring_words;
    u64 dma_reads;
};

enum class FlushOrigin : u32 {
    Other,
    Waited,
    GpuIdle,
    Budget,
    Fence,
    ListCopy,
    IdleHook,
    Count,
};

inline constexpr std::array<const char*, static_cast<size_t>(FlushOrigin::Count)>
    flush_origin_names{"other", "waited", "gpu idle", "budget", "fence", "list copy", "idle hook"};

struct ThreadData {
    std::array<u64, static_cast<size_t>(Zone::Count)> exclusive_ns{};
    std::array<u64, static_cast<size_t>(Zone::Count)> count{};
    std::array<u64, 80> counters{};
    std::array<u64, static_cast<size_t>(FlushOrigin::Count)> flushes{};
    u64 list_copy_done_ns{};
    u64 list_copy_done_count{};
    std::array<std::pair<u32, u64>, 16> same_executable{};
    std::array<u64, static_cast<size_t>(DrainSite::Count)> drain_ns{};
    std::array<u64, static_cast<size_t>(DrainSite::Count)> drain_count{};
    std::array<MacroCounts, 128> macros{};
    u64 child_ns{};
    u64 window_start{};
    u32 generation{};
};

inline thread_local ThreadData t_data;

struct Totals {
    std::array<u64, static_cast<size_t>(Zone::Count)> exclusive_ns{};
    std::array<u64, static_cast<size_t>(Zone::Count)> count{};
    std::array<u64, 10> counters{};
};
inline thread_local Totals t_totals;

struct PublishedTotals {
    explicit PublishedTotals(std::string thread_) : thread{std::move(thread_)} {}
    std::string thread;
    std::array<std::atomic<u64>, static_cast<size_t>(Zone::Count)> exclusive_ns{};
    std::array<std::atomic<u64>, static_cast<size_t>(Zone::Count)> count{};
    std::array<std::atomic<u64>, 10> counters{};
};

inline std::atomic<bool> g_publish{false};

inline std::mutex& PublishedMutex() {
    static std::mutex mutex;
    return mutex;
}

inline std::deque<PublishedTotals>& PublishedThreads() {
    static std::deque<PublishedTotals> threads;
    return threads;
}

inline thread_local const char* t_publish_name{};

inline void Publish(const char* thread_name, u64 now) {
    static thread_local u64 last_publish{};
    static thread_local PublishedTotals* published{};
    if (now - last_publish < 500'000) {
        return;
    }
    last_publish = now;
    if (published == nullptr) {
        std::scoped_lock lock{PublishedMutex()};
        auto& threads = PublishedThreads();
        const auto it = std::find_if(threads.begin(), threads.end(),
                                     [&](const PublishedTotals& t) { return t.thread == thread_name; });
        published = it != threads.end() ? &*it : &threads.emplace_back(thread_name);
    }
    for (size_t i = 0; i < t_totals.exclusive_ns.size(); ++i) {
        published->exclusive_ns[i].store(t_totals.exclusive_ns[i], std::memory_order_relaxed);
        published->count[i].store(t_totals.count[i], std::memory_order_relaxed);
    }
    for (size_t i = 0; i < t_totals.counters.size(); ++i) {
        published->counters[i].store(t_totals.counters[i], std::memory_order_relaxed);
    }
}

class Scope {
public:
    explicit Scope(Zone zone_) : zone{zone_}, enabled{Enabled()} {
        if (!enabled) {
            return;
        }
        parent_child_ns = t_data.child_ns;
        t_data.child_ns = 0;
        start = Now();
    }

    ~Scope() {
        if (!enabled) {
            return;
        }
        const u64 now = Now();
        const u64 elapsed = now - start;
        auto& data = t_data;
        const auto index = static_cast<size_t>(zone);
        data.exclusive_ns[index] += elapsed - data.child_ns;
        ++data.count[index];
        t_totals.exclusive_ns[index] += elapsed - data.child_ns;
        ++t_totals.count[index];
        data.child_ns = parent_child_ns + elapsed;
        if (t_publish_name != nullptr && g_publish.load(std::memory_order_relaxed)) {
            Publish(t_publish_name, now);
        }
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Zone zone;
    bool enabled;
    u64 start{};
    u64 parent_child_ns{};
};

enum class Counter : u32 {
    DownloadBytes,
    DownloadCopies,
    DmaReadBytes,
    DownloadBytesOnDmaPages,
    MethodWrites,
    SameValueWrites,
    AcquireChecks,
    AcquireWaits,
    DmaReadsEarly,
    DmaReadsWaitUnknown,
    DmaReadsWaitGpu,
    DmaReadsWaitWrite,
    AcquirePolls,
    AcquirePollsMet,
    DirectWrites,
    MacroWrites,
    SameExecutableWrites,
    DownloadAge60,
    DownloadAge120,
    DownloadAge600,
    DownloadAge3600,
    DownloadAgeOlder,
    DownloadAgeNone,
    BindMemoHits,
    BindMemoMisses,
    DmaReadsWriterSet,
    DmaReadsWriterSetFallback,
    DmaReadsOverlayNoWait,
    DmaReadsOverlayWaited,
    DmaReadsWaitWriteOther,
    DmaReadsWaitWriteCbLost,
    DmaReadsWaitWriteCbOlder,
    DmaReadsOverlayFallback,
    BankRechecksSkippedByFrame,
    BankLateChanges,
    DrawBeginCoalesced,
    PendingWaits,
    PendingWakePush,
    PendingWakeLatch,
    PendingWakeTimeout,
    CbWords,
    DroppedSameFirst,
    IndirectRecords,
    IndirectRecordsUnordered,
    SampledMemoHits,
    SampledMemoMisses,
    SampledFailNotRemembered,
    SampledFailMeta,
    SampledFailCbuf,
    SampledFailHandle,
    SampledFailTic,
    SampledFailTsc,
    SampledFailImage,
    SampledFailTable,
    SampledFailInvalidated,
    SampledFailView,
    Count,
};

static_assert(static_cast<size_t>(Counter::Count) <= std::tuple_size_v<decltype(ThreadData::counters)>);

inline std::atomic<u64> g_fencing_lock_ns{};
inline std::atomic<u64> g_fencing_written_bytes{};
inline std::atomic<u64> g_fencing_pops{};

inline std::unordered_set<u64>& DmaReadPages() {
    static std::unordered_set<u64> pages;
    return pages;
}

inline void Add(Counter counter, u64 amount) {
    if (Enabled()) {
        const size_t index = static_cast<size_t>(counter);
        t_data.counters[index] += amount;
        if (index < t_totals.counters.size()) {
            t_totals.counters[index] += amount;
        }
    }
}

inline void AddSameExecutable(u32 method) {
    if (!Enabled()) {
        return;
    }
    auto& slots = t_data.same_executable;
    ++t_data.counters[static_cast<size_t>(Counter::SameExecutableWrites)];
    size_t least = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
        if (slots[i].second != 0 && slots[i].first == method) {
            ++slots[i].second;
            return;
        }
        if (slots[i].second < slots[least].second) {
            least = i;
        }
    }
    slots[least].first = method;
    ++slots[least].second;
}

inline u64 CounterValue(Counter counter) {
    return t_data.counters[static_cast<size_t>(counter)];
}

inline void AddMacro(u32 id, u64 writes, u64 same_value, u64 ring_words, u64 dma_reads) {
    MacroCounts& counts = t_data.macros[id % t_data.macros.size()];
    ++counts.calls;
    counts.writes += writes;
    counts.same_value += same_value;
    counts.ring_words += ring_words;
    counts.dma_reads += dma_reads;
}

inline void AddDrain(DrainSite site, u64 start) {
    if (Enabled()) {
        const auto index = static_cast<size_t>(site);
        t_data.drain_ns[index] += Now() - start;
        ++t_data.drain_count[index];
    }
}

inline thread_local FlushOrigin t_flush_origin{FlushOrigin::Other};

class FlushOriginTag {
public:
    explicit FlushOriginTag(FlushOrigin origin) : enabled{Enabled()} {
        if (enabled) {
            previous = t_flush_origin;
            t_flush_origin = origin;
        }
    }
    ~FlushOriginTag() {
        if (enabled) {
            t_flush_origin = previous;
        }
    }

    FlushOriginTag(const FlushOriginTag&) = delete;
    FlushOriginTag& operator=(const FlushOriginTag&) = delete;

private:
    bool enabled;
    FlushOrigin previous{};
};

inline void AddFlush() {
    if (Enabled()) {
        ++t_data.flushes[static_cast<size_t>(t_flush_origin)];
    }
}

inline void AddListCopyDone(u64 recorded) {
    if (Enabled() && recorded != 0) {
        t_data.list_copy_done_ns += Now() - recorded;
        ++t_data.list_copy_done_count;
    }
}

inline void Report(const char* thread_name = "GPU thread") {
    if (!Enabled()) {
        return;
    }
    auto& data = t_data;
    const u64 now = Now();
    if (g_publish.load(std::memory_order_relaxed)) {
        t_publish_name = thread_name;
        Publish(thread_name, now);
    }
    const u32 generation = g_generation.load(std::memory_order_relaxed);
    if (data.window_start == 0 || data.generation != generation) {
        data = {};
        data.window_start = now;
        data.generation = generation;
        return;
    }
    const u64 window = now - data.window_start;
    if (window < g_window_ns.load(std::memory_order_relaxed)) {
        return;
    }
    u64 zoned{};
    for (size_t i = 1; i < data.exclusive_ns.size(); ++i) {
        zoned += data.exclusive_ns[i];
    }
    data.exclusive_ns[0] = window > zoned ? window - zoned : 0;
    std::string line;
    for (size_t i = 0; i < data.exclusive_ns.size(); ++i) {
        if (data.exclusive_ns[i] == 0 && data.count[i] == 0) {
            continue;
        }
        const double ms = static_cast<double>(data.exclusive_ns[i]) * 1000.0 / window;
        const double calls = static_cast<double>(data.count[i]) * 1e9 / window;
        line += fmt::format(" | {} {:.1f} ms ({:.0f}/s)", zone_names[i], ms, calls);
    }
    line += fmt::format(" | buffer downloads {:.0f} KiB in {:.0f} copies ({:.0f} KiB on pages "
                        "MME DMA reads) | MME DMA reads {:.0f} KiB",
                        static_cast<double>(data.counters[0]) * 1e9 / 1024.0 / window,
                        static_cast<double>(data.counters[1]) * 1e9 / window,
                        static_cast<double>(data.counters[3]) * 1e9 / 1024.0 / window,
                        static_cast<double>(data.counters[2]) * 1e9 / 1024.0 / window);
    line += fmt::format(" | 3D register writes {:.0f} ({:.0f} same value)",
                        static_cast<double>(data.counters[4]) * 1e9 / window,
                        static_cast<double>(data.counters[5]) * 1e9 / window);
    line += fmt::format(" | acquires {:.0f} ({:.0f} waited)",
                        static_cast<double>(data.counters[6]) * 1e9 / window,
                        static_cast<double>(data.counters[7]) * 1e9 / window);
    const auto per_second = [&](Counter counter) {
        return static_cast<double>(data.counters[static_cast<size_t>(counter)]) * 1e9 / window;
    };
    line += fmt::format(" | acquire polls {:.0f} ({:.0f} met)", per_second(Counter::AcquirePolls),
                        per_second(Counter::AcquirePollsMet));
    if (data.counters[static_cast<size_t>(Counter::PendingWaits)] != 0) {
        line += fmt::format(" | pending_wake sleeps {:.0f} (ended by push {:.0f}, latch {:.0f}, "
                            "timeout {:.0f})",
                            per_second(Counter::PendingWaits),
                            per_second(Counter::PendingWakePush),
                            per_second(Counter::PendingWakeLatch),
                            per_second(Counter::PendingWakeTimeout));
    }
    line += fmt::format(" | MME DMA reads without a drain {:.0f} (waited for: unknown writes "
                        "{:.0f}, GPU work {:.0f}, writes to the words {:.0f})",
                        static_cast<double>(data.counters[8]) * 1e9 / window,
                        static_cast<double>(data.counters[9]) * 1e9 / window,
                        static_cast<double>(data.counters[10]) * 1e9 / window,
                        static_cast<double>(data.counters[11]) * 1e9 / window);
    if (data.counters[static_cast<size_t>(Counter::DirectWrites)] != 0 || data.counters[static_cast<size_t>(Counter::MacroWrites)] != 0) {
        line += fmt::format(" | front 3D writes: direct {:.0f}, from macros {:.0f}",
                            static_cast<double>(data.counters[static_cast<size_t>(Counter::DirectWrites)]) * 1e9 / window,
                            static_cast<double>(data.counters[static_cast<size_t>(Counter::MacroWrites)]) * 1e9 / window);
    }
    if (data.counters[static_cast<size_t>(Counter::IndirectRecords)] != 0 ||
        data.counters[static_cast<size_t>(Counter::IndirectRecordsUnordered)] != 0) {
        line += fmt::format(" | indirect records {:.0f} ({:.0f} after unordered stores)",
                            per_second(Counter::IndirectRecords),
                            per_second(Counter::IndirectRecordsUnordered));
    }
    if (data.counters[static_cast<size_t>(Counter::DrawBeginCoalesced)] != 0) {
        line += fmt::format(" | draw.begin coalesced {:.0f}",
                            per_second(Counter::DrawBeginCoalesced));
    }
    if (data.counters[static_cast<size_t>(Counter::SameExecutableWrites)] != 0) {
        auto slots = data.same_executable;
        std::sort(slots.begin(), slots.end(),
                  [](const auto& a, const auto& b) { return a.second > b.second; });
        line += fmt::format(" | same-value executable writes sent {:.0f}, top:",
                            static_cast<double>(data.counters[static_cast<size_t>(Counter::SameExecutableWrites)]) * 1e9 / window);
        for (const auto& [method, count] : slots) {
            if (count != 0) {
                line += fmt::format(" {:#x} {:.0f},", method,
                                    static_cast<double>(count) * 1e9 / window);
            }
        }
        line.pop_back();
    }
    const auto per_second_kib = [&](size_t counter) {
        return static_cast<double>(data.counters[counter]) * 1e9 / 1024.0 / window;
    };
    line += fmt::format(" | downloads by preflush stamp age (KiB): <60f {:.0f}, <120f {:.0f}, "
                        "<600f {:.0f}, <3600f {:.0f}, older {:.0f}, none {:.0f}",
                        per_second_kib(static_cast<size_t>(Counter::DownloadAge60)), per_second_kib(static_cast<size_t>(Counter::DownloadAge120)), per_second_kib(static_cast<size_t>(Counter::DownloadAge600)),
                        per_second_kib(static_cast<size_t>(Counter::DownloadAge3600)), per_second_kib(static_cast<size_t>(Counter::DownloadAgeOlder)), per_second_kib(static_cast<size_t>(Counter::DownloadAgeNone)));
    if (data.count[static_cast<size_t>(Zone::Fence)] != 0) {
        const u64 lock_ns = g_fencing_lock_ns.exchange(0, std::memory_order_relaxed);
        const u64 written = g_fencing_written_bytes.exchange(0, std::memory_order_relaxed);
        const u64 pops = g_fencing_pops.exchange(0, std::memory_order_relaxed);
        line += fmt::format(" | fencing thread: buffer cache held {:.1f} ms for {:.0f} pops, "
                            "{:.0f} KiB written back",
                            static_cast<double>(lock_ns) * 1000.0 / window,
                            static_cast<double>(pops) * 1e9 / window,
                            static_cast<double>(written) * 1e9 / 1024.0 / window);
    }
    if (data.counters[static_cast<size_t>(Counter::BankRechecksSkippedByFrame)] != 0 ||
        data.counters[static_cast<size_t>(Counter::BankLateChanges)] != 0) {
        line += fmt::format(" | bank rechecks skipped by frame {:.0f}, bank late changes {:.0f}",
                            per_second(Counter::BankRechecksSkippedByFrame),
                            per_second(Counter::BankLateChanges));
    }
    if (data.counters[static_cast<size_t>(Counter::BindMemoHits)] != 0 || data.counters[static_cast<size_t>(Counter::BindMemoMisses)] != 0) {
        line += fmt::format(" | bind memo {:.0f} hits, {:.0f} misses",
                            static_cast<double>(data.counters[static_cast<size_t>(Counter::BindMemoHits)]) * 1e9 / window,
                            static_cast<double>(data.counters[static_cast<size_t>(Counter::BindMemoMisses)]) * 1e9 / window);
    }
    if (data.counters[static_cast<size_t>(Counter::SampledMemoHits)] != 0 ||
        data.counters[static_cast<size_t>(Counter::SampledMemoMisses)] != 0) {
        line += fmt::format(" | sampled memo {:.0f} hits, {:.0f} misses (not remembered {:.0f}, "
                            "meta {:.0f}, table {:.0f}, invalidated {:.0f}, view {:.0f}, cbuf {:.0f}, "
                            "handle {:.0f}, tic {:.0f}, tsc {:.0f}, image {:.0f})",
                            per_second(Counter::SampledMemoHits),
                            per_second(Counter::SampledMemoMisses),
                            per_second(Counter::SampledFailNotRemembered),
                            per_second(Counter::SampledFailMeta),
                            per_second(Counter::SampledFailTable),
                            per_second(Counter::SampledFailInvalidated),
                            per_second(Counter::SampledFailView),
                            per_second(Counter::SampledFailCbuf),
                            per_second(Counter::SampledFailHandle),
                            per_second(Counter::SampledFailTic),
                            per_second(Counter::SampledFailTsc),
                            per_second(Counter::SampledFailImage));
    }
    line += fmt::format(" | MME DMA reads past proven draws {:.0f} ({:.0f} drained: proof changed)",
                        static_cast<double>(data.counters[static_cast<size_t>(Counter::DmaReadsWriterSet)]) * 1e9 / window,
                        static_cast<double>(data.counters[static_cast<size_t>(Counter::DmaReadsWriterSetFallback)]) * 1e9 / window);
    line += fmt::format(" | MME DMA overlay reads {:.0f} without a wait, {:.0f} after one ({:.0f} "
                        "drained: proof changed) | writes to the words waits: other write {:.0f}, "
                        "constant buffer words lost {:.0f}, constant buffer write older {:.0f}",
                        per_second(Counter::DmaReadsOverlayNoWait),
                        per_second(Counter::DmaReadsOverlayWaited),
                        per_second(Counter::DmaReadsOverlayFallback),
                        per_second(Counter::DmaReadsWaitWriteOther),
                        per_second(Counter::DmaReadsWaitWriteCbLost),
                        per_second(Counter::DmaReadsWaitWriteCbOlder));
    std::string flushes;
    for (size_t i = 0; i < data.flushes.size(); ++i) {
        if (data.flushes[i] != 0) {
            flushes += fmt::format(" {} {:.0f},", flush_origin_names[i],
                                   static_cast<double>(data.flushes[i]) * 1e9 / window);
        }
    }
    if (!flushes.empty()) {
        flushes.pop_back();
        line += " | submits by origin:" + flushes;
    }
    if (data.list_copy_done_count != 0) {
        line += fmt::format(" | list copy: {:.0f} us from submit to done ({:.0f}/s)",
                            static_cast<double>(data.list_copy_done_ns) / 1000.0 /
                                static_cast<double>(data.list_copy_done_count),
                            static_cast<double>(data.list_copy_done_count) * 1e9 / window);
    }
    std::string drains;
    for (size_t i = 0; i < data.drain_count.size(); ++i) {
        if (data.drain_count[i] != 0) {
            drains += fmt::format(" {} {:.1f} ms ({:.0f}/s),", drain_site_names[i],
                                  static_cast<double>(data.drain_ns[i]) * 1000.0 / window,
                                  static_cast<double>(data.drain_count[i]) * 1e9 / window);
        }
    }
    if (!drains.empty()) {
        drains.pop_back();
        line += " | waits for the back by site:" + drains;
    }
    LOG_INFO(HW_GPU, "{} per second:{}", thread_name, line);
    {
        static constexpr std::array counter_names{
            "download_bytes",  "download_copies",   "mme_dma_read_bytes",
            "download_bytes_on_dma_pages", "method_writes", "same_value_writes",
            "acquire_checks",  "acquire_waits",     "dma_reads_early"};
        const double per_s = 1e9 / static_cast<double>(window);
        Snapshot snap{.thread = thread_name, .when_ns = now, .window_ns = window};
        for (size_t i = 0; i < data.exclusive_ns.size(); ++i) {
            if (data.exclusive_ns[i] != 0 || data.count[i] != 0) {
                snap.zones.push_back({zone_names[i],
                                      static_cast<double>(data.exclusive_ns[i]) * 1000.0 /
                                          static_cast<double>(window),
                                      static_cast<double>(data.count[i]) * per_s});
            }
        }
        for (size_t i = 0; i < counter_names.size(); ++i) {
            snap.counters.emplace_back(counter_names[i],
                                       static_cast<double>(data.counters[i]) * per_s);
        }
        for (const auto& [name, counter] : {
                 std::pair{"direct_writes", Counter::DirectWrites},
                 std::pair{"macro_writes", Counter::MacroWrites},
                 std::pair{"same_executable_writes", Counter::SameExecutableWrites},
                 std::pair{"cb_words", Counter::CbWords},
                 std::pair{"dropped_same_first", Counter::DroppedSameFirst},
             }) {
            snap.counters.emplace_back(
                name, static_cast<double>(data.counters[static_cast<size_t>(counter)]) * per_s);
        }
        std::scoped_lock lock{SnapshotMutex()};
        Snapshots()[thread_name] = std::move(snap);
    }
    std::array<u32, std::tuple_size_v<decltype(data.macros)>> order;
    std::iota(order.begin(), order.end(), 0U);
    std::partial_sort(order.begin(), order.begin() + 12, order.end(), [&data](u32 a, u32 b) {
        return data.macros[a].calls > data.macros[b].calls;
    });
    std::string macros;
    for (size_t i = 0; i < 12 && data.macros[order[i]].calls != 0; ++i) {
        const MacroCounts& counts = data.macros[order[i]];
        const double calls = static_cast<double>(counts.calls);
        macros += fmt::format("\n  macro {:#04x}: {:>9.0f} calls/s, {:5.2f} writes/call ({:5.2f} same "
                              "value), {:5.2f} ring words/call, {:7.0f} DMA reads/s",
                              order[i], calls * 1e9 / window,
                              static_cast<double>(counts.writes) / calls,
                              static_cast<double>(counts.same_value) / calls,
                              static_cast<double>(counts.ring_words) / calls,
                              static_cast<double>(counts.dma_reads) * 1e9 / window);
    }
    if (!macros.empty()) {
        LOG_INFO(HW_GPU, "{} macros per second (top 12 by calls):{}", thread_name, macros);
    }
    data = {};
    data.window_start = now;
    data.generation = generation;
}

}
