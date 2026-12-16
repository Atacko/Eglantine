// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <utility>
#include <boost/container/small_vector.hpp>

#include "common/common_types.h"
#include "common/range_sets.inc"

namespace Core::Memory {

/// Guest page ranges protected until their first CPU read. The caller holds read_trap_mutex
/// except for the lock-free Empty() check. All ranges are half-open, in pages.
class RasterizerReadTraps {
public:
    bool Empty() const {
        return empty.load(std::memory_order_relaxed);
    }

    template <typename IsCached, typename Protect>
    void Arm(u64 first, u64 end, IsCached&& cached, Protect&& protect) {
        // Whole images are rearmed even if only a few pages were read. Skip the protected
        // ranges and collect new runs separately so insertion cannot invalidate the walk.
        boost::container::small_vector<std::pair<u64, u64>, 4> runs;
        const auto collect = [&](u64 begin, u64 limit) {
            u64 start = begin;
            for (u64 page = begin; page < limit; ++page) {
                if (!cached(page)) {
                    if (start < page) {
                        runs.emplace_back(start, page);
                    }
                    start = page + 1;
                }
            }
            if (start < limit) {
                runs.emplace_back(start, limit);
            }
        };
        u64 cursor = first;
        ForEach(first, end, [&](u64 lower, u64 upper) {
            collect(cursor, lower);
            cursor = upper;
        });
        collect(cursor, end);
        for (const auto& [lower, upper] : runs) {
            armed.Add(lower, upper - lower);
            empty.store(false, std::memory_order_relaxed);
            protect(lower, upper);
        }
    }

    template <typename Func>
    void ForEach(u64 first, u64 end, Func&& func) const {
        armed.ForEachInRange(first, end - first, std::forward<Func>(func));
    }

    template <typename Func>
    void Disarm(u64 first, u64 end, Func&& unprotect) {
        ForEach(first, end, std::forward<Func>(unprotect));
        armed.Subtract(first, end - first);
        empty.store(armed.Empty(), std::memory_order_relaxed);
    }

private:
    Common::RangeSet<u64> armed;
    std::atomic<bool> empty{true};
};

} // namespace Core::Memory
