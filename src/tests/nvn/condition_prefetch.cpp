// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/nvn/nvn_condition_prefetch.h"
#include "video_core/renderer_vulkan/nvn/nvn_impl.h"

namespace {

using Vulkan::Nvn::ConditionPrefetch;
using Vulkan::Nvn::Pool;

ConditionPrefetch::Entry Make(u64 address, u32 mode, const Pool& pool, u64 offset,
                              u64 position = 0) {
    return {.address = address,
            .mode = mode,
            .slot = 0,
            .position = position,
            .pool_a = &pool,
            .offset_a = offset,
            .pool_b = &pool,
            .offset_b = offset + 16};
}

}

TEST_CASE("NVN condition prefetch: a predicate serves the same address, mode and pair only",
          "[nvn]") {
    Pool pool;
    Pool other;
    ConditionPrefetch prefetch;
    prefetch.Add(Make(0x1000, 1, pool, 0x100));
    CHECK(prefetch.Find(0x1000, 1, &pool, 0x100, &pool, 0x110) != nullptr);
    CHECK(prefetch.Find(0x1000, 0, &pool, 0x100, &pool, 0x110) == nullptr);
    CHECK(prefetch.Find(0x1010, 1, &pool, 0x110, &pool, 0x120) == nullptr);
    CHECK(prefetch.Find(0x1000, 1, &other, 0x100, &other, 0x110) == nullptr);
    CHECK(prefetch.Contains(0x1000, 1));
    CHECK_FALSE(prefetch.Contains(0x1000, 0));
}

TEST_CASE("NVN condition prefetch: a write to either counter drops the predicate", "[nvn]") {
    Pool pool;
    Pool other;
    ConditionPrefetch prefetch;
    const auto fill = [&] {
        prefetch.Clear();
        prefetch.Add(Make(0x1000, 0, pool, 0x100));
        prefetch.Add(Make(0x2000, 0, pool, 0x200));
    };
    fill();
    prefetch.Invalidate(other, 0x100, 0x200);
    prefetch.Invalidate(pool, 0x108, 8);
    prefetch.Invalidate(pool, 0x118, 8);
    prefetch.Invalidate(pool, 0xFF, 1);
    CHECK(prefetch.Size() == 2);
    prefetch.Invalidate(pool, 0x107, 1);
    CHECK_FALSE(prefetch.Contains(0x1000, 0));
    CHECK(prefetch.Contains(0x2000, 0));
    fill();
    prefetch.Invalidate(pool, 0x210, 16);
    CHECK(prefetch.Contains(0x1000, 0));
    CHECK_FALSE(prefetch.Contains(0x2000, 0));
    fill();
    prefetch.Invalidate(pool, 0, 0x10000);
    CHECK(prefetch.Empty());
    fill();
    prefetch.Invalidate(pool, 0x210, 0);
    CHECK_FALSE(prefetch.Contains(0x2000, 0));
    prefetch.Clear();
    prefetch.Add(Make(0x3000, 1, pool, 0x304));
    prefetch.Invalidate(pool, 0x308, 4);
    CHECK(prefetch.Empty());
}

TEST_CASE("NVN condition prefetch: a replaced predicate keeps the index right", "[nvn]") {
    Pool pool;
    ConditionPrefetch prefetch;
    prefetch.Add(Make(0x1000, 0, pool, 0x100));
    prefetch.Add(Make(0x1000, 0, pool, 0x400));
    CHECK(prefetch.Size() == 1);
    prefetch.Invalidate(pool, 0x100, 8);
    CHECK(prefetch.Contains(0x1000, 0));
    prefetch.Invalidate(pool, 0x410, 8);
    CHECK(prefetch.Empty());
}

TEST_CASE("NVN condition prefetch: predicates whose slot the ring handed out again are dropped",
          "[nvn]") {
    Pool pool;
    ConditionPrefetch prefetch;
    constexpr u64 RING = 2048;
    prefetch.Add(Make(0x1000, 0, pool, 0x100, 10));
    prefetch.Add(Make(0x2000, 0, pool, 0x200, 11));
    prefetch.DropRecycled(10 + RING, RING);
    CHECK(prefetch.Size() == 2);
    prefetch.DropRecycled(11 + RING, RING);
    CHECK_FALSE(prefetch.Contains(0x1000, 0));
    CHECK(prefetch.Contains(0x2000, 0));
    prefetch.DropRecycled(12 + RING, RING);
    CHECK(prefetch.Empty());
}
