// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <chrono>
#include <deque>
#include <unordered_map>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;

/// What the GPU time outside render passes goes to (GpuPassTimer).
enum class GpuTime : u32 {
    Outside = 0,
    Compute,
    MeshPrepass,
    TextureCopy,
    AstcTranscode,
    ImageUpload,
    Present,
    BufferCopy,
    Count,
};

/// EDEN_NX2_GPU_PASS_TIMING=1: GPU timestamps around every render pass of the scheduler's command
/// buffers. Every two seconds the log gets the GPU time spent inside render passes, grouped by
/// render area and attachment count, and outside them (compute, copies, clears, barriers).
/// Only the scheduler's worker thread calls it.
class GpuPassTimer {
public:
    static bool Enabled();

    explicit GpuPassTimer(const Device& device);
    ~GpuPassTimer();

    /// A new primary command buffer: takes a free query slot and resets it.
    void Begin(vk::CommandBuffer cmdbuf);
    void PassBegin(vk::CommandBuffer cmdbuf, u32 width, u32 height, u32 images);
    void PassEnd(vk::CommandBuffer cmdbuf);
    /// Work of this kind follows; inside a render pass it starts when the pass ends.
    void Category(vk::CommandBuffer cmdbuf, GpuTime category);
    /// Before the command buffer ends; reads finished slots back.
    void End(vk::CommandBuffer cmdbuf);

private:
    static constexpr u32 SLOTS = 16;
    static constexpr u32 QUERIES_PER_SLOT = 4096;

    void Mark(vk::CommandBuffer cmdbuf, u64 key);
    void Collect();
    void Report();

    struct Slot {
        std::vector<u64> keys;
        bool pending{};
    };

    struct Bucket {
        u64 ticks{};
        u64 count{};
    };

    const Device& device;
    vk::QueryPool pool;
    std::array<Slot, SLOTS> slots{};
    std::deque<u32> pending;
    s32 current{-1};
    bool in_pass{};
    GpuTime after_pass{GpuTime::Outside};
    u64 current_key{};
    std::unordered_map<u64, Bucket> buckets;
    u64 command_buffers{};
    u64 dropped{};
    std::chrono::steady_clock::time_point window_start{std::chrono::steady_clock::now()};
};

} // namespace Vulkan
