// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <atomic>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "video_core/vulkan_common/vulkan_wrapper.h"

#include "common/common_types.h"

namespace Vulkan::Nvn::Debug {

struct Config {
    u32 draw_log{};
    std::string dump_dir;
    std::string dump_spirv;
    std::vector<u64> dump_frames;
    u32 dump_max{400};
    u32 dump_width{};
    u32 dump_thumb{};
    u32 dump_divisor{1};
    u32 face{};
    bool no_depth{};
    u32 dump_count{1};
    u32 dump_pass{};
    u32 dump_draw{};
    u32 depth_probe{};
    std::vector<u32> only_draws;
    std::vector<u64> only_vs;
    bool op_log{};
    u64 watch_address{};
    u32 watch_size{64};
    u64 peek_program{};
    u32 peek_slot{};
    u64 peek_offset{};
    u32 peek_words{16};
    u64 log_backing_program{};
    u32 log_backing_max{8};
    bool poke_set{};
    u32 poke_index{};
    u32 poke_value{};
    u32 chase_word{};
    u64 chase_offset{};
    u32 chase_words{};
    bool cache_log{};
    u32 gpu_profile{};
    bool no_zero_size{};
    bool no_state_elide{};
    std::string costsplit;
    bool vertex_stage{true};
    bool index_stage{true};
    bool feedback_log{};
    bool shadow_storage{true};
    u64 shadow_max_bytes{u64{1} << 20};
    bool shadow_log{};
    u32 pool_mirror{0};
    u64 pool_mirror_max_bytes{u64{4096} << 20};
    u64 storage_budget_bytes{0};
    u64 trim_age_presents{0};
    bool trim_legacy{false};
    bool try_vma_device_strict{false};
    bool try_storage_vram{true};
    u64 try_storage_vram_max_bytes{u64{64} << 20};
    bool wb_monitor{false};
    u32 try_wb_lines{8};
    bool try_dispatch_order{false};
    bool try_flush_tracked{true};
    bool mirror_hash_always{false};
    bool raw_split_import{true};
    bool tex_hash_always{false};
    bool tex_page_hash{true};
    bool tex_flush_trusted{true};
    u32 try_invalidate_writeback{0};
    u32 try_barrier_merge{0};
    bool try_stage_span{true};
    bool try_ubo_mirror{false};
    bool try_vtx_mirror{true};
    u32 try_vtxcov{0};
    bool vtxcov_diag{false};
    bool diag_ro_raw_keep{false};
    bool try_raw_keep_entries{true};
    bool try_refused_shadow{true};
    u64 refused_shadow_max_bytes{u64{4} << 20};
    bool condition_prefetch{true};
    bool upload_log{};
    bool storage_census{};
    bool capture_present{};
    bool area_minification{true};
    bool astc_verify{};
    bool equal_lequal{};
    bool flip_viewport{};
    s32 depth_mode{-1};
    u32 early_first_us{300};
    u32 early_interval_us{1500};
    u32 early_pass_us{4000};
    bool tracing{};
};

extern bool g_timeline;
void TimelineEvent(const char* event, u64 seq, std::string_view detail = {});
[[nodiscard]] inline bool Timeline() {
    return g_timeline;
}

extern Config g_config;
[[nodiscard]] inline const Config& Get() {
    return g_config;
}
void Reload();

[[nodiscard]] bool FrameSelected(u64 present_index);


struct RequestState {
    u64 frame{};
    u32 pass{};
    u32 draw{};
    std::filesystem::path directory;
};

extern std::atomic<u32> g_request_phase;

[[nodiscard]] inline bool Tracing() {
    return g_config.tracing || g_request_phase.load(std::memory_order_relaxed) != 0;
}

void RequestDump(u32 pass, u32 draw, std::filesystem::path directory);

bool OnPresent(u64 present_index);

[[nodiscard]] const RequestState* RequestFor(u64 frame);

void ResetRequests();

void AppendLine(const std::filesystem::path& path, std::string_view text);

[[nodiscard]] u32 PixelBytes(VkFormat format, VkImageAspectFlags aspect);

struct PendingDump {
    std::string path;
    u32 width{};
    u32 height{};
    VkFormat format{};
    VkImageAspectFlags aspect{};
    std::filesystem::path report;
    u32 thumb_width{};
};

std::string WriteTga(const PendingDump& dump, std::span<const u8> pixels);

[[nodiscard]] bool ToRgba8(VkFormat format, VkImageAspectFlags aspect, u32 width, u32 height,
                           std::span<const u8> pixels, std::vector<u8>& rgba);

}
