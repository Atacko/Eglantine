// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cstdlib>
#include <string>
#include <utility>

#include <fmt/format.h>

#include "common/logging.h"
#include "video_core/renderer_vulkan/vk_gpu_pass_timer.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {
namespace {
constexpr u64 OUTSIDE_KEY = 0;
constexpr u64 END_KEY = ~0ULL;
constexpr u64 CATEGORY_BIT = 1ULL << 41;
constexpr std::array<const char*, static_cast<size_t>(GpuTime::Count)> CATEGORY_NAMES{
    "outside", "compute", "mesh prepass", "texture copies", "ASTC transcode", "image uploads",
    "present", "buffer copies",
};

u64 PassKey(u32 width, u32 height, u32 images) {
    return (u64{width} & 0xffff) | ((u64{height} & 0xffff) << 16) | (u64{images} << 32) |
           (1ULL << 40);
}
} // Anonymous namespace

bool GpuPassTimer::Enabled() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_GPU_PASS_TIMING");
        return value != nullptr && value[0] != '0';
    }();
    return enabled;
}

GpuPassTimer::GpuPassTimer(const Device& device_) : device{device_} {
    pool = device.GetLogical().CreateQueryPool({
        .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .queryType = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount = SLOTS * QUERIES_PER_SLOT,
        .pipelineStatistics = 0,
    });
    LOG_INFO(Render_Vulkan, "GPU pass timing on ({} ns per tick)", device.GetTimestampPeriod());
}

GpuPassTimer::~GpuPassTimer() = default;

void GpuPassTimer::Begin(vk::CommandBuffer cmdbuf) {
    current = -1;
    in_pass = false;
    after_pass = GpuTime::Outside;
    for (u32 index = 0; index < SLOTS; ++index) {
        if (!slots[index].pending) {
            current = static_cast<s32>(index);
            break;
        }
    }
    if (current < 0) {
        ++dropped;
        return;
    }
    slots[current].keys.clear();
    cmdbuf.ResetQueryPool(*pool, static_cast<u32>(current) * QUERIES_PER_SLOT, QUERIES_PER_SLOT);
    Mark(cmdbuf, OUTSIDE_KEY);
}

void GpuPassTimer::PassBegin(vk::CommandBuffer cmdbuf, u32 width, u32 height, u32 images) {
    in_pass = true;
    Mark(cmdbuf, PassKey(width, height, images));
}

void GpuPassTimer::PassEnd(vk::CommandBuffer cmdbuf) {
    in_pass = false;
    const GpuTime category = std::exchange(after_pass, GpuTime::Outside);
    Mark(cmdbuf, category == GpuTime::Outside ? OUTSIDE_KEY
                                               : CATEGORY_BIT | static_cast<u64>(category));
}

void GpuPassTimer::Category(vk::CommandBuffer cmdbuf, GpuTime category) {
    if (in_pass) {
        after_pass = category;
        return;
    }
    Mark(cmdbuf, category == GpuTime::Outside ? OUTSIDE_KEY
                                               : CATEGORY_BIT | static_cast<u64>(category));
}

void GpuPassTimer::End(vk::CommandBuffer cmdbuf) {
    if (current >= 0) {
        Slot& slot = slots[current];
        // The last query of the slot is kept for this mark.
        cmdbuf.WriteTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *pool,
                              static_cast<u32>(current) * QUERIES_PER_SLOT +
                                  static_cast<u32>(slot.keys.size()));
        slot.keys.push_back(END_KEY);
        slot.pending = true;
        pending.push_back(static_cast<u32>(current));
        current = -1;
        ++command_buffers;
    }
    Collect();
    if (std::chrono::steady_clock::now() - window_start >= std::chrono::seconds{2}) {
        Report();
    }
}

void GpuPassTimer::Mark(vk::CommandBuffer cmdbuf, u64 key) {
    if (current < 0) {
        return;
    }
    Slot& slot = slots[current];
    if (slot.keys.size() + 1 >= QUERIES_PER_SLOT) {
        return;
    }
    cmdbuf.WriteTimestamp(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, *pool,
                          static_cast<u32>(current) * QUERIES_PER_SLOT +
                              static_cast<u32>(slot.keys.size()));
    slot.keys.push_back(key);
}

void GpuPassTimer::Collect() {
    std::vector<u64> stamps;
    while (!pending.empty()) {
        const u32 index = pending.front();
        Slot& slot = slots[index];
        const u32 count = static_cast<u32>(slot.keys.size());
        stamps.resize(count);
        const VkResult result = device.GetLogical().GetQueryResults(
            *pool, index * QUERIES_PER_SLOT, count, count * sizeof(u64), stamps.data(),
            sizeof(u64), VK_QUERY_RESULT_64_BIT);
        if (result == VK_NOT_READY) {
            return;
        }
        if (result == VK_SUCCESS) {
            for (u32 i = 0; i + 1 < count; ++i) {
                Bucket& bucket = buckets[slot.keys[i]];
                bucket.ticks += stamps[i + 1] >= stamps[i] ? stamps[i + 1] - stamps[i] : 0;
                ++bucket.count;
            }
        }
        slot.pending = false;
        pending.pop_front();
    }
}

void GpuPassTimer::Report() {
    const auto now = std::chrono::steady_clock::now();
    const double seconds = std::chrono::duration<double>(now - window_start).count();
    window_start = now;
    const double period_ms = static_cast<double>(device.GetTimestampPeriod()) / 1e6;
    const auto per_second = [&](u64 ticks) {
        return static_cast<double>(ticks) * period_ms / seconds;
    };
    std::vector<std::pair<u64, Bucket>> sorted(buckets.begin(), buckets.end());
    std::sort(sorted.begin(), sorted.end(),
              [](const auto& a, const auto& b) { return a.second.ticks > b.second.ticks; });
    u64 total{};
    u64 inside{};
    std::string categories;
    for (const auto& [key, bucket] : sorted) {
        total += bucket.ticks;
        if ((key & CATEGORY_BIT) != 0) {
            categories += fmt::format(", {} {:.0f}", CATEGORY_NAMES[key & 0xff],
                                      per_second(bucket.ticks));
        } else if (key != OUTSIDE_KEY) {
            inside += bucket.ticks;
        }
    }
    std::string top;
    size_t shown{};
    for (const auto& [key, bucket] : sorted) {
        if (key == OUTSIDE_KEY || (key & CATEGORY_BIT) != 0) {
            continue;
        }
        if (shown++ == 12) {
            break;
        }
        top += fmt::format(" | {}x{}/{}: {:.1f} ms/s in {:.0f}/s", key & 0xffff,
                           (key >> 16) & 0xffff, (key >> 32) & 0xff, per_second(bucket.ticks),
                           static_cast<double>(bucket.count) / seconds);
    }
    const auto outside = buckets.find(OUTSIDE_KEY);
    LOG_INFO(Render_Vulkan,
             "GPU pass timing: {:.0f} ms/s measured, {:.0f} in passes, {:.0f} other outside{} "
             "({:.0f} command buffers/s, {} unprofiled){}",
             per_second(total), per_second(inside),
             outside != buckets.end() ? per_second(outside->second.ticks) : 0.0, categories,
             static_cast<double>(command_buffers) / seconds, dropped, top);
    buckets.clear();
    command_buffers = 0;
    dropped = 0;
}

} // namespace Vulkan
