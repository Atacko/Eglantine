// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "common/common_types.h"

namespace Vulkan::Nvn {

struct DebugReadSegment {
    u64 gpu_address{};
    u64 size{};
    u64 pool_serial{};
    u64 pool_offset{};
    u64 virtual_serial{};
    bool through_virtual{};
};

struct DebugReadPlan {
    std::vector<DebugReadSegment> segments;
    std::string error;
};

template <typename PoolsByAddress, typename PoolsBySerial, typename IsVirtual>
[[nodiscard]] DebugReadPlan PlanDebugRead(const PoolsByAddress& by_address,
                                          const PoolsBySerial& by_serial, IsVirtual&& is_virtual,
                                          u64 address, u64 size) {
    DebugReadPlan plan;
    u64 done = 0;
    while (done < size) {
        const u64 at = address + done;
        const u64 left = size - done;
        auto it = by_address.upper_bound(at);
        if (it == by_address.begin()) {
            plan.error = fmt::format("GPU address {:#x} is not inside an NVN memory pool", at);
            return plan;
        }
        --it;
        const auto& pool = *it->second;
        if (at - pool.address >= pool.size) {
            plan.error = fmt::format("GPU address {:#x} is not inside an NVN memory pool (the "
                                     "nearest pool below, {} at {:#x}, ends at {:#x})",
                                     at, pool.serial, pool.address, pool.address + pool.size);
            return plan;
        }
        const u64 offset = at - pool.address;
        const u64 in_pool = (std::min)(left, pool.size - offset);
        if (!is_virtual(pool)) {
            plan.segments.push_back({.gpu_address = at,
                                     .size = in_pool,
                                     .pool_serial = pool.serial,
                                     .pool_offset = offset});
            done += in_pool;
            continue;
        }
        const auto& runs = pool.virtual_runs;
        auto run = runs.upper_bound(offset);
        const bool inside = run != runs.begin() && [&] {
            const auto previous = std::prev(run);
            return offset < previous->first + previous->second.size;
        }();
        if (!inside) {
            plan.error =
                run == runs.end()
                    ? fmt::format("GPU address {:#x} is an unmapped page of virtual pool {} "
                                  "(offset {:#x}; nothing is mapped after it)",
                                  at, pool.serial, offset)
                    : fmt::format("GPU address {:#x} is an unmapped page of virtual pool {} "
                                  "(offset {:#x}; the next mapping starts at offset {:#x})",
                                  at, pool.serial, offset, run->first);
            return plan;
        }
        --run;
        const auto& mapping = run->second;
        const u64 within = offset - run->first;
        const u64 length = (std::min)(in_pool, mapping.size - within);
        const auto physical = by_serial.find(mapping.physical_serial);
        if (physical == by_serial.end() || physical->second == nullptr) {
            plan.error = fmt::format("virtual pool {} maps GPU address {:#x} to pool {}, which no "
                                     "longer exists",
                                     pool.serial, at, mapping.physical_serial);
            return plan;
        }
        const u64 physical_offset = mapping.physical_offset + within;
        if (physical_offset >= physical->second->size ||
            length > physical->second->size - physical_offset) {
            plan.error = fmt::format("virtual pool {} maps GPU address {:#x} past the end of pool "
                                     "{} (offset {:#x}, {} bytes, pool size {:#x})",
                                     pool.serial, at, mapping.physical_serial, physical_offset,
                                     length, physical->second->size);
            return plan;
        }
        plan.segments.push_back({.gpu_address = at,
                                 .size = length,
                                 .pool_serial = mapping.physical_serial,
                                 .pool_offset = physical_offset,
                                 .virtual_serial = pool.serial,
                                 .through_virtual = true});
        done += length;
    }
    return plan;
}

}
