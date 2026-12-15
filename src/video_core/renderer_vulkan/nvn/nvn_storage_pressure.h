// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>

#include "common/common_types.h"

namespace Vulkan::Nvn {

struct StoragePressure {
    u64 excess{};
    bool hard{};
};

[[nodiscard]] constexpr StoragePressure MeasureStoragePressure(u64 budget, u64 occupied,
                                                               u64 replay_slack) {
    if (budget == 0) {
        return {};
    }
    const bool hard = occupied > budget;
    // The allocator can reuse holes, but they need not fit an image or its memory type.
    // Bound the credit so soft trim still starts before the physical heap fills.
    const u64 credit = hard ? 0 : (std::min)({replay_slack, budget / 16, occupied});
    const u64 used = occupied - credit;
    const u64 threshold = budget - (budget * 15) / 100;
    return {used > threshold ? used - threshold : 0, hard};
}

// The memory budget moves independently of the cache. Under hard pressure, first shed
// cold images towards the device target. A small part of the existing cache budget can
// absorb a working set that would otherwise be evicted and uploaded every few presents.
// Above that allowance, even those images are eligible, oldest first.
struct StorageTrimPlan {
    u64 target{};
    u64 budget_target{};
    u64 working_set_target{};
    bool hard{};
    bool pressure{};

    static constexpr u64 FULL_RECYCLE_BUDGET = u64{256} << 20;
    u64 recycle_budget{FULL_RECYCLE_BUDGET};

    static constexpr u64 MIN_IDLE = 16;
    static constexpr u64 PRESSURE_IDLE = 60;
    static constexpr u64 BUDGET_IDLE = 180;

    // A live target that returned soon after eviction competes with one-use assets.
    // Give it a second pass behind cold images. Still reclaim it when those do not
    // suffice, and never change the eviction order during hard device pressure.
    [[nodiscard]] constexpr bool DeferRebuiltTarget(u64 now, u64 demoted, u64 idle) const {
        return !hard && demoted <= now && now - demoted < BUDGET_IDLE * 4 &&
               idle < BUDGET_IDLE * 2;
    }

    // Return the cache size below which an image should be kept. A spill does not release
    // device memory, and restoring a stand-in requires both decoding and re-encoding.
    [[nodiscard]] constexpr u64 GuestImageTarget(u64 idle, bool device_local, bool standin) const {
        if (!hard) {
            const u64 keep = pressure && device_local ? PRESSURE_IDLE : BUDGET_IDLE;
            return idle < keep ? ~u64{0} : target;
        }
        if (idle < MIN_IDLE) {
            return ~u64{0};
        }
        if (idle < PRESSURE_IDLE || ((!device_local || standin) && idle < BUDGET_IDLE)) {
            return working_set_target;
        }
        return target;
    }
};

[[nodiscard]] constexpr StorageTrimPlan PlanStorageTrim(u64 bytes, u64 cache_budget,
                                                        u64 device_budget,
                                                        StoragePressure pressure) {
    const u64 budget_target = cache_budget / 10 * 9;
    u64 target = bytes > cache_budget ? budget_target : bytes;
    if (pressure.excess != 0) {
        // Use the same floor on both sides of the heap budget. Otherwise crossing it
        // can stop reclamation until a much larger burst has to be discarded at once.
        const u64 floor = (std::min)(device_budget / 4, cache_budget * 3 / 4);
        const u64 shed = pressure.excess + device_budget / 32;
        const u64 remaining = bytes - (std::min)(bytes, shed);
        target = (std::min)(target, (std::max)(floor, remaining));
    }
    const u64 allowance = (std::min)(device_budget / 32, cache_budget / 12);
    const u64 working_set_target = (std::max)(target, (std::min)(budget_target, target + allowance));
    // Cache a few small allocations even under sustained pressure. Count real allocation
    // bytes and let a small device or a small configured cache shrink this pool too.
    const u64 recycle_budget = pressure.excess != 0
                                   ? (std::min)({device_budget / 128, cache_budget / 64, u64{64} << 20})
                                   : StorageTrimPlan::FULL_RECYCLE_BUDGET;
    return {target, budget_target, working_set_target, pressure.hard, pressure.excess != 0,
            recycle_budget};
}

} // namespace Vulkan::Nvn
