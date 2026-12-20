// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>

#include "common/common_types.h"

namespace Common::FrameStats {

enum class Cause : u32 {
    GuestAcquireWait,
    GuestSyncWait,
    GuestPace,
    LegacyFence,
    LegacyComposite,
    PipelineCompile,
    PoolBacking,
    RawTableRebuild,
    TextureUpload,
    CoherencyCheck,
    HeldBack,
    ReplayExecute,
    QueueSubmit,
    PresentBlit,
    PresentIdle,
    PresentAcquire,
    DrawPipeline,
    BuildDescriptors,
    PreparePass,
    MirrorWriteback,
    PresentHandOver,
    EncodeWait,
    EncodeInline,
    Count,
};

constexpr std::array<const char*, static_cast<size_t>(Cause::Count)> CauseNames{
    "guest_acquire", "guest_syncwait", "guest_pace",     "legacy_fence", "legacy_composite",
    "pipeline",      "pool_backing",   "raw_table",      "tex_upload",   "coherency",
    "held_back",     "replay_exec",    "queue_submit",   "present_blit", "present_idle",
    "present_acquire", "draw_pipeline", "descriptors", "prepare_pass", "mirror_writeback",
    "present_handover", "encode_wait", "encode_inline",
};

namespace Detail {
extern const bool g_enabled;
extern std::array<std::atomic<u64>, static_cast<size_t>(Cause::Count)> g_stall_ns;
}

[[nodiscard]] inline bool Enabled() {
    return Detail::g_enabled;
}

inline void AddStall(Cause cause, u64 ns) {
    if (Detail::g_enabled) {
        Detail::g_stall_ns[static_cast<size_t>(cause)].fetch_add(ns, std::memory_order_relaxed);
    }
}

class Scope {
public:
    explicit Scope(Cause cause_) : cause{cause_}, active{Detail::g_enabled} {
        if (active) {
            start = std::chrono::steady_clock::now();
        }
    }
    ~Scope() {
        if (active) {
            AddStall(cause, static_cast<u64>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                 std::chrono::steady_clock::now() - start)
                                                 .count()));
        }
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Cause cause;
    bool active;
    std::chrono::steady_clock::time_point start{};
};

void OnPresent(std::chrono::steady_clock::time_point now);
[[nodiscard]] u64 PresentCount();

void DumpNow(const std::filesystem::path& directory);

}
