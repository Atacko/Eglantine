// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <string_view>

#include "common/common_types.h"
#include "common/logging.h"

namespace VideoCommon::Nx2Perf {

enum class Opt : unsigned {
    Bounds,
    Method,
    CbBatch,
    CleanWords,
    IndexRebind,
    UsageTracker,
    FrontSleep,
    SubmitBudget,
    FragmentBarrier,
    FenceFlush,
    PipelineRetention,
    SortedPageBatches,
    QmdScratch,
    QueryDiagnostics,
    QueryUploadScratch,
    MacroReadEarly,
    MacroReadCbOverlay,
    MacroReadWriterSet,
    PreflushAging,
    EagerPublish,
    FrontSameFirst,
    FrontClassTable,
    FrontRun,
    MacroBatch,
    MacroBorrow,
    MacroState,
    DownloadBatch,
    PipelineFastCache,
    DrawPreamble,
    BindMemo,
    SubmitWhileWaited,
    PipelineKeepPreloaded,
    BankOncePerFrame,
    DirtyGatherFast,
    HandlePageCache,
    DmaForward,
    DrawBeginCoalesce,
    PendingWake,
    DiagDrawLite,
    ShaderBuildBudget,
    ComputeRebuildAsync,
    ComputePreloadVariants,
    StaleTargetSkip,
    GeometryConsistency,
    BuildOrderPriority,
    ReplayDiskRecordings,
    QueueDeferredTranslation,
    StageInFlight,
    SharedPipelineLayouts,
    TranslationPriority,
    SavedPipelineLayouts,
    HelpWhileInFlight,
    Count,
};

inline constexpr std::array<std::string_view, static_cast<size_t>(Opt::Count)> opt_names{
    "bounds", "method", "cb_batch", "clean_words", "index_rebind", "usage_tracker", "front_sleep",
    "submit_budget", "fragment_barrier", "fence_flush", "pipeline_retention", "sorted_page_batches",
    "qmd_scratch", "query_diagnostics", "query_upload_scratch", "macro_read_early",
    "macro_read_cb_overlay", "macro_read_writer_set", "preflush_aging", "eager_publish",
    "front_same_first", "front_class_table", "front_run", "macro_batch", "macro_borrow",
    "macro_state", "download_batch", "pipeline_fast_cache", "draw_preamble", "bind_memo",
    "submit_while_waited", "pipeline_keep_preloaded", "bank_once_per_frame", "dirty_gather_fast",
    "handle_page_cache", "dma_forward", "draw_begin_coalesce", "pending_wake", "diag_draw_lite",
    "shader_build_budget", "compute_rebuild_async", "compute_preload_variants", "stale_target_skip",
    "geometry_consistency", "build_order_priority", "replay_disk_recordings",
    "queue_deferred_translation", "stage_in_flight", "shared_pipeline_layouts",
    "translation_priority", "saved_pipeline_layouts",
    "help_while_in_flight",
};

static_assert(static_cast<size_t>(Opt::Count) <= 64, "the off-mask is 64 bits");
static_assert(
    [] {
        for (const std::string_view name : opt_names) {
            if (name.empty()) {
                return false;
            }
        }
        return true;
    }(),
    "every switch needs a name in opt_names");

constexpr u64 Bit(Opt opt) {
    return u64{1} << static_cast<unsigned>(opt);
}

constexpr bool IsOff(u64 mask, size_t index) {
    return ((mask >> index) & 1) != 0;
}

inline constexpr u64 DefaultOffMask() {
    u64 mask = 0;
    for (const Opt opt : {Opt::MacroReadCbOverlay, Opt::MacroReadWriterSet, Opt::PreflushAging,
                          Opt::EagerPublish, Opt::FrontSameFirst, Opt::FrontClassTable,
                          Opt::FrontRun, Opt::MacroBatch, Opt::MacroBorrow, Opt::MacroState,
                          Opt::DownloadBatch, Opt::PipelineFastCache, Opt::DrawPreamble,
                          Opt::BindMemo, Opt::SubmitWhileWaited, Opt::DmaForward,
                          Opt::BankOncePerFrame, Opt::DrawBeginCoalesce, Opt::PendingWake,
                          Opt::DiagDrawLite}) {
        mask |= Bit(opt);
    }
    return mask;
}

inline u64 ParseOffMask(bool safe, std::string_view on, std::string_view off) {
    u64 mask = safe ? DefaultOffMask() : u64{0};
    while (!on.empty()) {
        const size_t comma = on.find(',');
        const std::string_view name = on.substr(0, comma);
        for (size_t i = 0; i < opt_names.size(); ++i) {
            if (name == opt_names[i]) {
                mask &= ~Bit(static_cast<Opt>(i));
            }
        }
        on = comma == std::string_view::npos ? std::string_view{} : on.substr(comma + 1);
    }
    while (!off.empty()) {
        const size_t comma = off.find(',');
        const std::string_view name = off.substr(0, comma);
        bool known = false;
        for (size_t i = 0; i < opt_names.size(); ++i) {
            if (name == opt_names[i]) {
                mask |= Bit(static_cast<Opt>(i));
                known = true;
            }
        }
        if (!known && !name.empty()) {
            LOG_WARNING(HW_GPU, "Nx2Perf: unknown name {} in EDEN_NX2_PERF_OFF", name);
        }
        off = comma == std::string_view::npos ? std::string_view{} : off.substr(comma + 1);
    }
    return mask;
}

inline bool Enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_PERF_OPT");
        return value == nullptr || value[0] != '0';
    }();
    return enabled;
}

namespace detail {
inline std::atomic<u64> live_off_mask{~u64{0}};
u64 InitOffMask();
}

inline bool On(Opt opt) {
    u64 off = detail::live_off_mask.load(std::memory_order_relaxed);
    if (off == ~u64{0}) [[unlikely]] {
        off = detail::InitOffMask();
    }
    return !IsOff(off, static_cast<size_t>(opt));
}

inline bool Verify() {
    static const bool verify = [] {
        const char* value = std::getenv("EDEN_NX2_PERF_VERIFY");
        return value != nullptr && value[0] == '1';
    }();
    return verify;
}

}
