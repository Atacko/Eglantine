// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>

#include "common/settings.h"
#include "common/vtx_hle_settings.h"

namespace Settings::VtxHle {

namespace {

constexpr Reason Emulated = Reason::EmulatedGpuOnly;
constexpr Reason NotYet = Reason::NotYetSupported;

constexpr std::array<Entry, 20> UNAPPLIED{{
    {"gpu_accuracy", Emulated},
    {"dma_accuracy", Emulated},
    {"gpu_fence_behavior", Emulated},
    {"sync_memory_operations", Emulated},
    {"skip_cpu_inner_invalidation", Emulated},
    {"enable_compute_pipelines", Emulated},
    {"sample_shading_fraction", Emulated},
    {"vertex_input_dynamic_state", Emulated},
    {"barrier_feedback_loops", Emulated},
    {"fix_bloom_effects", Emulated},
    {"accelerate_astc", Emulated},
    {"gpu_unswizzle_enabled", Emulated},
    {"gpu_unswizzle_texture_size", Emulated},
    {"gpu_unswizzle_stream_size", Emulated},
    {"gpu_unswizzle_chunk_size", Emulated},
    {"anti_aliasing", NotYet},
    {"post_shader_enabled", NotYet},
    {"post_shader_chain", NotYet},
    {"frame_gen", NotYet},
    {"frame_gen_type", NotYet},
}};

}

std::span<const Entry> Unapplied() {
    return UNAPPLIED;
}

const Entry* Find(std::string_view key) {
    const auto it = std::ranges::find(UNAPPLIED, key, &Entry::key);
    return it != UNAPPLIED.end() ? &*it : nullptr;
}

bool IsActive(const PathQuery& query) {
    if (query.game_running) {
        return query.running_hle;
    }
    return query.vulkan &&
           ChooseNvnHle(query.environment, query.selected, query.switch2_program).hle;
}

}
