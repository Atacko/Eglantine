// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <vector>

#include "common/common_types.h"

namespace Vulkan::Nvn {

/// Mappings of a physical pool into one virtual pool, built in virtual order.
/// A physical interval can have multiple virtual aliases, including nested subranges.
class SparseWriteRanges {
public:
    void Add(u64 physical, u64 size, u64 address) {
        if (size == 0 || size > ~u64{0} - physical || size > ~u64{0} - address) {
            return;
        }
        runs.push_back({physical, physical + size, address});
        indexed = false;
    }

    template <typename Visit>
    void ForEachOverlap(u64 begin, u64 end, Visit&& visit) {
        if (begin >= end) {
            return;
        }
        // Delay sorting until a write actually hits this physical pool. Remapping a
        // streaming atlas does not force a sort of all of its backing pools.
        if (!indexed) {
            std::ranges::sort(runs, {}, &Run::begin);
            u64 furthest = 0;
            for (auto& run : runs) {
                run.prefix_end = furthest = (std::max)(furthest, run.end);
            }
            indexed = true;
        }
        auto it = std::ranges::upper_bound(runs, begin, {}, &Run::prefix_end);
        for (; it != runs.end() && it->begin < end; ++it) {
            if (it->end > begin) {
                visit(it->address + ((std::max)(begin, it->begin) - it->begin),
                      it->address + ((std::min)(end, it->end) - it->begin));
            }
        }
    }

private:
    struct Run {
        u64 begin;
        u64 end;
        u64 address;
        u64 prefix_end{};
    };
    std::vector<Run> runs;
    bool indexed{};
};

} // namespace Vulkan::Nvn
