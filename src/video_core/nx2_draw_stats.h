// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <string>

#ifdef _MSC_VER
#include <intrin.h>
#endif

#include "common/common_types.h"
#include "common/logging.h"

namespace VideoCommon::Nx2DrawStats {


enum class Site : u32 {
    FindBufferIndex,
    FindBufferVertex,
    FindBufferUniform,
    FindBufferStorage,
    FindBufferTexture,
    FindBufferOther,
    HandleRead,
    SamplerLookup,
    ImageViewLookup,
    UniformSmall,
    UniformSmallBinds,
    UniformTickMiss,
    UniformMedium,
    UniformBank,
    StageBindUniform,
    StageBindStorage,
    StageBindTexture,
    LockPrepareDraw,
    LockInlineMemory,
    LockInvalidation,
    LockCpuWrite,
    Count,
};

inline constexpr std::array<const char*, static_cast<size_t>(Site::Count)> SiteNames{
    "FindBuffer (index)",     "FindBuffer (vertex)",  "FindBuffer (uniform)",
    "FindBuffer (storage)",   "FindBuffer (texture)", "FindBuffer (other)",
    "texture handle read",    "GetSamplerId",         "VisitImageView",
    "uniform bind <= 4 KiB",  "small binds: reused (tick)", "equal bytes, other tick",
    "uniform bind 4-64 KiB", "uniform bind 64 KiB bank",
    "stage bind: uniform",    "stage bind: storage",  "stage bind: texture",
    "lock: PrepareDraw",      "lock: inline memory",  "lock: invalidation",
    "lock: CPU write fault"};

inline const bool g_bind_stats_enabled = std::getenv("EDEN_NX2_BIND_STATS") != nullptr;

inline const bool g_bind_stats_hash = [] {
    const char* value = std::getenv("EDEN_NX2_BIND_STATS");
    return value != nullptr && value[0] == 'h';
}();

[[nodiscard]] inline bool Enabled() {
    return g_bind_stats_enabled;
}

[[nodiscard]] inline bool HashContents() {
    return g_bind_stats_hash;
}

struct Probe {
    std::atomic<u64> calls{0};
    std::atomic<u64> hits{0};
    std::atomic<u64> cycles{0};
};

inline std::array<Probe, static_cast<size_t>(Site::Count)> g_probes{};
inline std::atomic<u64> g_draws{0};

[[nodiscard]] inline u64 Cycles() {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return __rdtsc();
#elif defined(__x86_64__) || defined(__i386__)
    return __builtin_ia32_rdtsc();
#else
    return static_cast<u64>(std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

inline thread_local Site t_find_site = Site::FindBufferOther;

class FindCaller {
public:
    explicit FindCaller(Site site) : previous{t_find_site} {
        t_find_site = site;
    }
    ~FindCaller() {
        t_find_site = previous;
    }
    FindCaller(const FindCaller&) = delete;
    FindCaller& operator=(const FindCaller&) = delete;

private:
    Site previous;
};

class Timer {
public:
    explicit Timer(Site site_) : site{site_}, enabled{Enabled()} {
        if (enabled) {
            start = Cycles();
        }
    }
    ~Timer() {
        if (!enabled) {
            return;
        }
        Probe& probe = g_probes[static_cast<size_t>(site)];
        probe.calls.fetch_add(1, std::memory_order_relaxed);
        probe.cycles.fetch_add(Cycles() - start, std::memory_order_relaxed);
        if (hit) {
            probe.hits.fetch_add(1, std::memory_order_relaxed);
        }
    }
    Timer(const Timer&) = delete;
    Timer& operator=(const Timer&) = delete;

    bool hit{};

private:
    Site site;
    bool enabled;
    u64 start{};
};

class LockTimer {
public:
    explicit LockTimer(Site site_) : site{site_}, enabled{Enabled()} {
        if (enabled) {
            start = Cycles();
        }
    }
    void Acquired() {
        if (!enabled) {
            return;
        }
        const u64 waited = Cycles() - start;
        Probe& probe = g_probes[static_cast<size_t>(site)];
        probe.calls.fetch_add(1, std::memory_order_relaxed);
        probe.cycles.fetch_add(waited, std::memory_order_relaxed);
        if (waited < 1500) {
            probe.hits.fetch_add(1, std::memory_order_relaxed);
        }
    }

private:
    Site site;
    bool enabled;
    u64 start{};
};

inline void Note(Site site, bool hit) {
    if (!Enabled()) {
        return;
    }
    Probe& probe = g_probes[static_cast<size_t>(site)];
    probe.calls.fetch_add(1, std::memory_order_relaxed);
    if (hit) {
        probe.hits.fetch_add(1, std::memory_order_relaxed);
    }
}

[[nodiscard]] inline bool SameAsLast(u64 key, u64 value) {
    struct Entry {
        u64 key;
        u64 value;
    };
    static thread_local std::array<Entry, 8192> table{};
    Entry& entry = table[(key ^ (key >> 13) ^ (key >> 29)) % table.size()];
    const bool same = entry.key == key && entry.value == value;
    entry = Entry{key, value};
    return same;
}

[[nodiscard]] inline u64 HashBytes(const u8* data, size_t size) {
    u64 hash = 0xcbf29ce484222325ULL;
    size_t i = 0;
    for (; i + 8 <= size; i += 8) {
        u64 word;
        std::memcpy(&word, data + i, 8);
        hash = (hash ^ word) * 0x100000001b3ULL;
    }
    for (; i < size; ++i) {
        hash = (hash ^ data[i]) * 0x100000001b3ULL;
    }
    return hash;
}

inline void OnDraw() {
    if (!Enabled()) {
        return;
    }
    static const auto first_time = std::chrono::steady_clock::now();
    static const u64 first_cycles = Cycles();
    static std::atomic<u64> window_cycles{0};
    static std::atomic<std::chrono::steady_clock::rep> window_time{0};
    const u64 draws = g_draws.fetch_add(1, std::memory_order_relaxed) + 1;
    if (draws % 20000 != 0) {
        return;
    }
    const double elapsed_ns = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() -
                                                             first_time)
            .count());
    const double cycles_per_ns = static_cast<double>(Cycles() - first_cycles) / elapsed_ns;
    std::string text;
    for (size_t i = 0; i < g_probes.size(); ++i) {
        Probe& probe = g_probes[i];
        const u64 calls = probe.calls.exchange(0);
        const u64 hits = probe.hits.exchange(0);
        const u64 cycles = probe.cycles.exchange(0);
        if (calls == 0) {
            continue;
        }
        text += fmt::format("\n  {:<26} {:6.2f}/draw  hit {:5.1f}%  {:6.0f} ns/call  {:6.2f} us/draw",
                            SiteNames[i], static_cast<double>(calls) / 20000.0,
                            100.0 * static_cast<double>(hits) / static_cast<double>(calls),
                            static_cast<double>(cycles) / static_cast<double>(calls) / cycles_per_ns,
                            static_cast<double>(cycles) / cycles_per_ns / 1000.0 / 20000.0);
    }
    LOG_INFO(HW_GPU, "nx2 draw probes (20000 draws):{}", text);
}

}
