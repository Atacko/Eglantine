// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <random>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/nvn/nvn_sparse_writes.h"

namespace {

using Vulkan::Nvn::SparseWriteRanges;
using Span = std::pair<u64, u64>;

struct RunSpec {
    u64 physical;
    u64 size;
    u64 address;
};

std::vector<Span> Visit(SparseWriteRanges& ranges, u64 begin, u64 end) {
    std::vector<Span> spans;
    ranges.ForEachOverlap(begin, end, [&](u64 first, u64 last) { spans.emplace_back(first, last); });
    std::ranges::sort(spans);
    return spans;
}

std::vector<Span> Reference(const std::vector<RunSpec>& runs, u64 begin, u64 end) {
    std::vector<Span> spans;
    if (begin >= end) {
        return spans;
    }
    for (const RunSpec& run : runs) {
        const u64 run_end = run.physical + run.size;
        const u64 lo = std::max(begin, run.physical);
        const u64 hi = std::min(end, run_end);
        if (lo < hi) {
            spans.emplace_back(run.address + (lo - run.physical), run.address + (hi - run.physical));
        }
    }
    std::ranges::sort(spans);
    return spans;
}

}

TEST_CASE("Sparse write ranges report nothing when empty", "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    CHECK(Visit(ranges, 0, 100).empty());
}

TEST_CASE("Sparse write ranges map a partial overlap to guest addresses",
          "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    ranges.Add(0x1000, 0x100, 0x9000);
    CHECK(Visit(ranges, 0x1080, 0x1200) == std::vector<Span>{{0x9080, 0x9100}});
    CHECK(Visit(ranges, 0x0f00, 0x1010) == std::vector<Span>{{0x9000, 0x9010}});
    CHECK(Visit(ranges, 0x1000, 0x1100) == std::vector<Span>{{0x9000, 0x9100}});
}

TEST_CASE("Sparse write ranges treat ends as exclusive", "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    ranges.Add(0x1000, 0x100, 0x9000);
    CHECK(Visit(ranges, 0x1100, 0x1200).empty());
    CHECK(Visit(ranges, 0x0f00, 0x1000).empty());
    CHECK(Visit(ranges, 0x1050, 0x1050).empty());
    CHECK(Visit(ranges, 0x1060, 0x1050).empty());
}

TEST_CASE("Sparse write ranges reject empty and overflowing runs", "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    ranges.Add(0x1000, 0, 0x9000);
    ranges.Add(~u64{0} - 0x10, 0x20, 0x9000);
    ranges.Add(0x2000, 0x20, ~u64{0} - 0x10);
    CHECK(Visit(ranges, 0, ~u64{0}).empty());
}

TEST_CASE("Sparse write ranges find a short run behind a long one", "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    ranges.Add(0x0000, 0x10000, 0x100000);
    ranges.Add(0x0100, 0x10, 0x200000);
    ranges.Add(0x8000, 0x10, 0x300000);
    CHECK(Visit(ranges, 0x8004, 0x8008) ==
          std::vector<Span>{{0x108004, 0x108008}, {0x300004, 0x300008}});
}

TEST_CASE("Sparse write ranges re-index after a later add", "[nvn][sparse-writes]") {
    SparseWriteRanges ranges;
    ranges.Add(0x2000, 0x100, 0xa000);
    CHECK(Visit(ranges, 0x1000, 0x3000) == std::vector<Span>{{0xa000, 0xa100}});
    ranges.Add(0x1000, 0x100, 0xb000);
    CHECK(Visit(ranges, 0x1000, 0x3000) ==
          std::vector<Span>{{0xa000, 0xa100}, {0xb000, 0xb100}});
}

TEST_CASE("Sparse write ranges match a brute-force reference", "[nvn][sparse-writes]") {
    std::mt19937_64 rng{0x5eed};
    for (int round = 0; round < 200; ++round) {
        SparseWriteRanges ranges;
        std::vector<RunSpec> runs;
        const int count = static_cast<int>(rng() % 24);
        for (int i = 0; i < count; ++i) {
            const RunSpec run{rng() % 0x4000, 1 + rng() % 0x800, (rng() % 0x100) << 16};
            runs.push_back(run);
            ranges.Add(run.physical, run.size, run.address);
        }
        for (int query = 0; query < 20; ++query) {
            const u64 begin = rng() % 0x5000;
            const u64 end = begin + rng() % 0x1000;
            INFO("round " << round << " query [" << begin << ", " << end << ")");
            CHECK(Visit(ranges, begin, end) == Reference(runs, begin, end));
        }
    }
}
