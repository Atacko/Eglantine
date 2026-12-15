// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <span>

#include "video_core/vulkan_common/vma.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan {

constexpr u64 UnusedAllocationBytes(const VmaBudget& budget) {
    const VmaStatistics& stats = budget.statistics;
    return stats.blockBytes - (std::min)(stats.blockBytes, stats.allocationBytes);
}

constexpr u64 AllocatedUsage(u64 driver_usage, const VmaBudget& budget) {
    return driver_usage - (std::min)(driver_usage, UnusedAllocationBytes(budget));
}

constexpr Device::DeviceMemoryPressure CalculateDeviceMemoryPressure(
    std::span<const size_t> counted_heaps, size_t main_heap, u64 main_budget,
    std::span<const VkDeviceSize> heap_usage, std::span<const VmaBudget> renderer_budgets,
    std::span<const VmaBudget> replay_budgets) {
    Device::DeviceMemoryPressure pressure{
        .budget = main_budget,
        .occupied = heap_usage[main_heap],
        .replay_allocator_slack =
            replay_budgets.empty() ? 0 : UnusedAllocationBytes(replay_budgets[main_heap]),
    };
    for (const size_t heap : counted_heaps) {
        if (heap != main_heap) {
            // Keep the budget and usage offsets equal for heaps other than the main one.
            const u64 other = AllocatedUsage(heap_usage[heap], renderer_budgets[heap]);
            pressure.budget += other;
            pressure.occupied += other;
        }
    }
    return pressure;
}

} // namespace Vulkan
