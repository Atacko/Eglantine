// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#include <array>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "video_core/renderer_vulkan/nvn/nvn_barrier_track.h"

namespace {

using Vulkan::Nvn::BarrierMergeMask;
using Vulkan::Nvn::BarrierTracker;
using Vulkan::Nvn::BufferAccess;
using Vulkan::Nvn::PassReadTracker;

VkBuffer Buffer(std::uintptr_t value) {
    return reinterpret_cast<VkBuffer>(value);
}

BufferAccess Read(std::uintptr_t buffer, u64 begin, u64 end) {
    return {Buffer(buffer), begin, end, false};
}

BufferAccess Write(std::uintptr_t buffer, u64 begin, u64 end) {
    return {Buffer(buffer), begin, end, true};
}

bool Conflicts(const BarrierTracker& tracker, std::initializer_list<BufferAccess> accesses) {
    const std::vector<BufferAccess> list{accesses};
    return tracker.Conflicts(list);
}

void Note(BarrierTracker& tracker, std::initializer_list<BufferAccess> accesses) {
    const std::vector<BufferAccess> list{accesses};
    tracker.Note(list);
}

}

TEST_CASE("NVN barrier track: nothing noted means nothing conflicts", "[nvn][barrier]") {
    BarrierTracker tracker;
    CHECK(tracker.Empty());
    CHECK_FALSE(Conflicts(tracker, {Write(1, 0, 64)}));
    CHECK_FALSE(Conflicts(tracker, {Read(1, 0, 64), Write(2, 0, 64)}));
}

TEST_CASE("NVN barrier track: read after write, write after read and write after write overlap",
          "[nvn][barrier]") {
    struct Case {
        bool first_writes;
        bool second_writes;
        bool conflicts;
    };
    for (const Case test : {Case{true, false, true},
                            Case{false, true, true},
                            Case{true, true, true},
                            Case{false, false, false}}) {
        INFO("first writes " << test.first_writes << " second writes " << test.second_writes);
        BarrierTracker tracker;
        Note(tracker, {BufferAccess{Buffer(1), 100, 200, test.first_writes}});
        CHECK_FALSE(tracker.Empty());
        CHECK(Conflicts(tracker, {BufferAccess{Buffer(1), 150, 160, test.second_writes}}) ==
              test.conflicts);
        CHECK(Conflicts(tracker, {BufferAccess{Buffer(1), 199, 300, test.second_writes}}) ==
              test.conflicts);
        CHECK(Conflicts(tracker, {BufferAccess{Buffer(1), 0, 101, test.second_writes}}) ==
              test.conflicts);
        CHECK(Conflicts(tracker, {BufferAccess{Buffer(1), 0, 1000, test.second_writes}}) ==
              test.conflicts);
    }
}

TEST_CASE("NVN barrier track: ranges that share no byte need no barrier", "[nvn][barrier]") {
    BarrierTracker tracker;
    Note(tracker, {Write(1, 100, 200)});
    CHECK_FALSE(Conflicts(tracker, {Write(1, 200, 300)}));
    CHECK_FALSE(Conflicts(tracker, {Write(1, 0, 100)}));
    CHECK_FALSE(Conflicts(tracker, {Read(1, 200, 201)}));
    CHECK_FALSE(Conflicts(tracker, {Write(2, 100, 200)}));
    CHECK_FALSE(Conflicts(tracker, {Read(2, 0, 1000), Write(3, 0, 1000)}));
    CHECK(Conflicts(tracker, {Write(2, 0, 10), Read(1, 150, 151)}));
}

TEST_CASE("NVN buffer barriers preserve separate ranges across bucket collisions",
          "[nvn][barrier]") {
    BarrierTracker tracker;
    for (std::uintptr_t i = 1; i <= BarrierTracker::MAX_RANGES; ++i) {
        Note(tracker, {Write(i << 24, i, i + 1)});
    }
    CHECK_FALSE(tracker.Saturated());
    for (std::uintptr_t i = 1; i <= BarrierTracker::MAX_RANGES; ++i) {
        CHECK(Conflicts(tracker, {Read(i << 24, i, i + 1)}));
        CHECK_FALSE(Conflicts(tracker, {Read(i << 24, i + 1, i + 2)}));
    }
    Note(tracker, {Write(1 << 24, 2, 3)});
    CHECK_FALSE(tracker.Saturated());
    CHECK(Conflicts(tracker, {Read(1 << 24, 2, 3)}));
    tracker.Clear();
    Note(tracker, {Read(2 << 24, 2, 3)});
    CHECK_FALSE(Conflicts(tracker, {Read(2 << 24, 2, 3)}));
}

TEST_CASE("NVN barrier track: a barrier forgets everything before it", "[nvn][barrier]") {
    BarrierTracker tracker;
    Note(tracker, {Write(1, 0, 4096), Read(2, 0, 4096)});
    CHECK(Conflicts(tracker, {Read(1, 0, 4)}));
    CHECK(Conflicts(tracker, {Write(2, 0, 4)}));
    tracker.Clear();
    CHECK(tracker.Empty());
    CHECK_FALSE(Conflicts(tracker, {Read(1, 0, 4)}));
    CHECK_FALSE(Conflicts(tracker, {Write(2, 0, 4)}));
}

TEST_CASE("NVN barrier track: a write-back chain over disjoint entries keeps one barrier",
          "[nvn][barrier]") {
    constexpr std::uintptr_t MIRROR = 10;
    constexpr std::uintptr_t SNAPSHOT = 11;
    constexpr std::uintptr_t POOL = 12;
    constexpr u64 REACH = 256;
    const auto write_back = [&](u64 begin, u64 end, u64 snapshot_offset) {
        return std::array<BufferAccess, 3>{
            Read(MIRROR, begin > REACH ? begin - REACH : 0, end + REACH),
            Read(SNAPSHOT, snapshot_offset, snapshot_offset + (end - begin)),
            Write(POOL, begin > REACH ? begin - REACH : 0, end + REACH),
        };
    };
    BarrierTracker tracker;
    const auto first = write_back(0x1000, 0x2000, 0);
    const auto second = write_back(0x8000, 0x9000, 0x1000);
    const auto third = write_back(0x20000, 0x20400, 0x2000);
    CHECK_FALSE(tracker.Conflicts(first));
    tracker.Note(first);
    CHECK_FALSE(tracker.Conflicts(second));
    tracker.Note(second);
    CHECK_FALSE(tracker.Conflicts(third));
    tracker.Note(third);
    CHECK(tracker.Conflicts(first));
    CHECK(Conflicts(tracker, {Read(POOL, 0x8800, 0x8900)}));
    CHECK(Conflicts(tracker, {Write(MIRROR, 0x1000, 0x1010)}));
    CHECK(Conflicts(tracker, {Write(MIRROR, 0x2000, 0x2100)}));
    CHECK_FALSE(Conflicts(tracker, {Write(MIRROR, 0x3000, 0x4000)}));
}

TEST_CASE("NVN barrier track: neighbouring entries within the line reach keep their barrier",
          "[nvn][barrier]") {
    constexpr u64 REACH = 256;
    BarrierTracker tracker;
    Note(tracker, {Write(1, 0x1000 - REACH, 0x2000 + REACH)});
    CHECK(Conflicts(tracker, {Write(1, 0x2000 + 64 - REACH, 0x3000 + REACH)}));
    CHECK_FALSE(Conflicts(tracker, {Write(1, 0x2000 + 2 * REACH, 0x3000 + REACH)}));
}

TEST_CASE("NVN barrier track: copy-in then snapshot of the same range is a hazard",
          "[nvn][barrier]") {
    constexpr std::uintptr_t POOL = 1;
    constexpr std::uintptr_t MIRROR = 2;
    constexpr std::uintptr_t SNAPSHOT = 3;
    BarrierTracker tracker;
    Note(tracker, {Read(POOL, 0x4000, 0x6000), Write(MIRROR, 0x4000, 0x6000)});
    CHECK(Conflicts(tracker, {Read(MIRROR, 0x4000, 0x5000), Write(SNAPSHOT, 0, 0x1000)}));
    CHECK_FALSE(Conflicts(tracker, {Read(MIRROR, 0x8000, 0x9000), Write(SNAPSHOT, 0x1000, 0x2000)}));
}

TEST_CASE("NVN barrier track: same-direction ranges of one buffer are joined", "[nvn][barrier]") {
    BarrierTracker tracker;
    Note(tracker, {Write(1, 0, 100), Write(1, 100, 200), Write(1, 50, 150), Read(1, 500, 600)});
    CHECK(tracker.Size() == 2);
    CHECK(Conflicts(tracker, {Read(1, 190, 191)}));
    CHECK_FALSE(Conflicts(tracker, {Read(1, 200, 500)}));
    Note(tracker, {Read(1, 0, 10)});
    CHECK(tracker.Size() == 3);
}

TEST_CASE("NVN barrier track: too many ranges or a malformed access make everything conflict",
          "[nvn][barrier]") {
    {
        BarrierTracker tracker;
        for (u64 i = 0; i < BarrierTracker::MAX_RANGES; ++i) {
            Note(tracker, {Write(1, i * 1000, i * 1000 + 10)});
        }
        CHECK_FALSE(tracker.Saturated());
        CHECK_FALSE(Conflicts(tracker, {Write(1, 500, 510)}));
        Note(tracker, {Write(1, 900000, 900010)});
        CHECK(tracker.Saturated());
        CHECK_FALSE(tracker.Empty());
        CHECK(Conflicts(tracker, {Write(7, 0, 4)}));
        CHECK(Conflicts(tracker, {Read(7, 0, 4)}));
        tracker.Clear();
        CHECK(tracker.Empty());
        CHECK_FALSE(Conflicts(tracker, {Write(7, 0, 4)}));
    }
    {
        BarrierTracker tracker;
        CHECK(Conflicts(tracker, {BufferAccess{VK_NULL_HANDLE, 0, 4, true}}));
        Note(tracker, {BufferAccess{VK_NULL_HANDLE, 0, 4, true}});
        CHECK(tracker.Saturated());
        CHECK(Conflicts(tracker, {Read(1, 0, 4)}));
    }
    {
        BarrierTracker tracker;
        Note(tracker, {Write(1, 8, 8)});
        CHECK(tracker.Empty());
        CHECK_FALSE(Conflicts(tracker, {Write(1, 0, 100)}));
        Note(tracker, {Write(1, 0, 100)});
        CHECK_FALSE(Conflicts(tracker, {Write(1, 8, 8)}));
        CHECK(Conflicts(tracker, {Read(1, 20, 10)}));
    }
}

TEST_CASE("NVN barrier merge: the switch's values select the parts", "[nvn][barrier]") {
    using namespace Vulkan::Nvn;
    constexpr u32 ALL = BARRIER_MERGE_BUFFERS | BARRIER_MERGE_INLINE | BARRIER_MERGE_ADJACENT;
    CHECK(BarrierMergeMask(0) == 0);
    CHECK(BarrierMergeMask(1) == ALL);
    CHECK(BarrierMergeMask(2) == BARRIER_MERGE_BUFFERS);
    CHECK(BarrierMergeMask(3) == BARRIER_MERGE_INLINE);
    CHECK(BarrierMergeMask(4) == BARRIER_MERGE_ADJACENT);
    CHECK(BarrierMergeMask(7) == ALL);
}

TEST_CASE("NVN pass reads: a write over slots read before a kept barrier needs a pass end",
          "[nvn][barrier]") {
    const int pool{};
    const int other{};
    PassReadTracker reads;
    reads.NoteRead(&pool, 0x3d0, 0x3d0 + 0x5dc00);
    CHECK_FALSE(reads.WriteConflicts(&pool, 0x3d0, 0x400));
    reads.OnBarrier();
    CHECK(reads.AnyOrdered());
    CHECK(reads.WriteConflicts(&pool, 0x3d0, 0x400));
    CHECK(reads.WriteConflicts(&pool, 0x400, 0x5dfd0));
    CHECK_FALSE(reads.WriteConflicts(&pool, 0, 0x3d0));
    CHECK_FALSE(reads.WriteConflicts(&pool, 0x5dfd0, 0x60000));
    CHECK_FALSE(reads.WriteConflicts(&other, 0x3d0, 0x400));
    CHECK_FALSE(reads.WriteConflicts(&pool, 0x3d0, 0x3d0));
}

TEST_CASE("NVN pass reads: reads after the last barrier stay unordered", "[nvn][barrier]") {
    const int pool{};
    PassReadTracker reads;
    reads.OnBarrier();
    CHECK_FALSE(reads.AnyOrdered());
    reads.NoteRead(&pool, 0, 64);
    reads.OnBarrier();
    reads.NoteRead(&pool, 256, 512);
    CHECK(reads.WriteConflicts(&pool, 0, 64));
    CHECK_FALSE(reads.WriteConflicts(&pool, 256, 512));
    reads.OnBarrier();
    CHECK(reads.WriteConflicts(&pool, 256, 512));
}

TEST_CASE("NVN pass reads: unknown reads conflict with every write, a new pass forgets them",
          "[nvn][barrier]") {
    const int pool{};
    PassReadTracker reads;
    reads.NoteRead(&pool, 256, 512);
    reads.OnBarrier();
    reads.NoteUnknownRead();
    CHECK(reads.CoversAllReads());
    CHECK(reads.WriteConflicts(&pool, 256, 512));
    CHECK_FALSE(reads.WriteConflicts(&pool, 0, 64));
    reads.OnBarrier();
    CHECK(reads.WriteConflicts(&pool, 0, 64));
    reads.OnBarrier();
    CHECK(reads.CoversAllReads());
    reads.Clear();
    CHECK_FALSE(reads.CoversAllReads());
    CHECK_FALSE(reads.AnyOrdered());
    CHECK_FALSE(reads.WriteConflicts(&pool, 0, 64));
}

TEST_CASE("NVN pass reads: indexed resources remain distinct across growth and pass resets",
          "[nvn][barrier]") {
    int pools[257]{};
    PassReadTracker reads;
    for (size_t i = 0; i < 257; ++i) {
        reads.NoteRead(&pools[i], i, i + 1);
    }
    reads.OnBarrier();
    for (size_t i = 0; i < 257; ++i) {
        reads.NoteRead(&pools[i], i + 1, i + 2);
        CHECK(reads.WriteConflicts(&pools[i], i, i + 1));
        CHECK_FALSE(reads.WriteConflicts(&pools[i], i + 1, i + 2));
    }
    reads.Clear();
    reads.NoteRead(&pools[256], 1, 2);
    reads.OnBarrier();
    CHECK_FALSE(reads.WriteConflicts(&pools[0], 0, 1));
    CHECK(reads.WriteConflicts(&pools[256], 1, 2));
}
