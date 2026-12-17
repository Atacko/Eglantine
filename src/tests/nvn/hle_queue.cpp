// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <cstring>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "tests/nvn/hle_rig.h"
#include "video_core/nvn/guest_memory.h"

using namespace NvnHleTest;
using VideoCommon::Nvn::GuestTag;
using VideoCommon::Nvn::GUEST_TAG_MAGIC;
using VideoCommon::Nvn::ObjectKind;
using VideoCommon::Nvn::TextureDesc;

namespace {

constexpr u64 POOL = Rig::Obj(0);
constexpr u64 QUEUE = Rig::Obj(1);
constexpr u64 BUILDER = Rig::Obj(4);
constexpr u64 WINDOW = Rig::Obj(6);
constexpr u64 LABEL = Rig::SCRATCH + 0x100;

TextureDesc WindowTextureDesc() {
    TextureDesc desc{};
    desc.target = 1;
    desc.format = 0x25;
    desc.width = 64;
    desc.height = 64;
    desc.depth = 1;
    desc.levels = 1;
    return desc;
}

void MakeWindow(Rig& rig, u32 count) {
    REQUIRE(rig.recorder.MemoryPoolInitialize(POOL, Rig::STORAGE, Rig::STORAGE_SIZE, 0));
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    for (u32 i = 0; i < count; ++i) {
        const u64 texture = Rig::Obj(20 + i);
        REQUIRE(rig.recorder.TextureInitialize(texture, WindowTextureDesc(), POOL,
                                               0x10000ull * i));
        rig.memory.Put<u64>(Rig::SCRATCH + 8 * i, texture);
    }
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnWindowBuilderSetTextures",
             {Rig::I(BUILDER), Rig::I(count), Rig::I(Rig::SCRATCH)});
    REQUIRE(rig.Call("nvnWindowInitialize", {Rig::I(WINDOW), Rig::I(BUILDER)}) == 1);
}

std::vector<u8> Bytes(Rig& rig, u64 va, size_t size) {
    std::vector<u8> bytes(size);
    REQUIRE(rig.memory.Read(va, bytes.data(), size));
    return bytes;
}

}

TEST_CASE("nvn hle queue: nvnQueueBuilderGetFlags, nvnQueueBuilderGetMemory, "
          "nvnQueueBuilderGetMemorySize and nvnQueueBuilderSetQueuePriority round trip",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnQueueBuilderGetFlags", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetMemory", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetMemorySize", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetQueuePriority", {Rig::I(BUILDER)}) == 100);

    rig.Call("nvnQueueBuilderSetFlags", {Rig::I(BUILDER), Rig::I(0x12)});
    CHECK(rig.Call("nvnQueueBuilderGetFlags", {Rig::I(BUILDER)}) == 0x12);
    rig.Call("nvnQueueBuilderSetFlags", {Rig::I(BUILDER), Rig::I(0xFFFF'FFFFull)});
    CHECK(rig.Call("nvnQueueBuilderGetFlags", {Rig::I(BUILDER)}) == 0xFFFF'FFFFull);

    rig.Call("nvnQueueBuilderSetQueueMemory",
             {Rig::I(BUILDER), Rig::I(0x7000'0000), Rig::I(0x20000)});
    CHECK(rig.Call("nvnQueueBuilderGetMemory", {Rig::I(BUILDER)}) == 0x7000'0000);
    CHECK(rig.Call("nvnQueueBuilderGetMemorySize", {Rig::I(BUILDER)}) == 0x20000);
    rig.Call("nvnQueueBuilderSetQueueMemory",
             {Rig::I(BUILDER), Rig::I(0x7000'1000), Rig::I(0x40000)});
    CHECK(rig.Call("nvnQueueBuilderGetMemory", {Rig::I(BUILDER)}) == 0x7000'1000);
    CHECK(rig.Call("nvnQueueBuilderGetMemorySize", {Rig::I(BUILDER)}) == 0x40000);

    rig.Call("nvnQueueBuilderSetQueuePriority", {Rig::I(BUILDER), Rig::I(250)});
    CHECK(rig.Call("nvnQueueBuilderGetQueuePriority", {Rig::I(BUILDER)}) == 250);
    rig.Call("nvnQueueBuilderSetQueuePriority", {Rig::I(BUILDER), Rig::I(1)});
    CHECK(rig.Call("nvnQueueBuilderGetQueuePriority", {Rig::I(BUILDER)}) == 1);

    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnQueueBuilderGetFlags", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetMemory", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetMemorySize", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetQueuePriority", {Rig::I(BUILDER)}) == 100);
}

TEST_CASE("nvn hle queue: nvnQueueBuilderGetZero returns zero without touching the builder",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnQueueBuilderSetFlags", {Rig::I(BUILDER), Rig::I(0x2)});
    rig.Call("nvnQueueBuilderSetQueuePriority", {Rig::I(BUILDER), Rig::I(200)});
    const auto before = Bytes(rig, BUILDER, 0x40);
    CHECK(rig.Call("nvnQueueBuilderGetPrimaryQueue", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnQueueBuilderGetPrimaryQueue", {Rig::I(BUILDER)}) == 0);
    CHECK(Bytes(rig, BUILDER, 0x40) == before);
}

TEST_CASE("nvn hle queue: nvnQueueBuilderNoOp leaves the builder and sink alone",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnQueueBuilderSetFlags", {Rig::I(BUILDER), Rig::I(0x2)});
    const auto before = Bytes(rig, BUILDER, 0x40);
    CHECK(rig.Call("nvnQueueBuilderSetPrimaryQueue", {Rig::I(BUILDER), Rig::I(QUEUE)}) == BUILDER);
    CHECK(rig.Call("nvnQueueResetMemoryUsageCounts", {Rig::I(QUEUE)}) == QUEUE);
    CHECK(Bytes(rig, BUILDER, 0x40) == before);
    CHECK(rig.sink.submissions.empty());
    CHECK(rig.sink.pools.empty());
}

TEST_CASE("nvn hle queue: nvnQueueFinalize clears the queue tag and queue index",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    GuestTag tag = rig.memory.Get<GuestTag>(QUEUE);
    CHECK(tag.magic == GUEST_TAG_MAGIC);
    CHECK(tag.kind == static_cast<u32>(ObjectKind::Queue));
    const auto first = rig.recorder.QueueIndex(QUEUE);
    REQUIRE(first.has_value());
    rig.Call("nvnQueueFinalize", {Rig::I(QUEUE)});
    CHECK(rig.memory.Get<GuestTag>(QUEUE).magic != GUEST_TAG_MAGIC);
    CHECK_FALSE(rig.recorder.QueueIndex(QUEUE).has_value());
    CHECK(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    tag = rig.memory.Get<GuestTag>(QUEUE);
    CHECK(tag.magic == GUEST_TAG_MAGIC);
    CHECK(tag.kind == static_cast<u32>(ObjectKind::Queue));
    const auto second = rig.recorder.QueueIndex(QUEUE);
    REQUIRE(second.has_value());
    CHECK(*second != *first);
    rig.Call("nvnQueueFinalize", {Rig::I(QUEUE)});
    rig.Call("nvnQueueFinalize", {Rig::I(QUEUE)});
    CHECK(rig.memory.Get<GuestTag>(QUEUE).magic != GUEST_TAG_MAGIC);
}

TEST_CASE("nvn hle queue: nvnQueueGetError answers zero and changes nothing",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    const GuestTag tag = rig.memory.Get<GuestTag>(QUEUE);
    const auto index = rig.recorder.QueueIndex(QUEUE);
    CHECK(rig.Call("nvnQueueGetError", {Rig::I(QUEUE)}) == 0);
    CHECK(rig.runtime.presents.load() == 0);
    CHECK(rig.sink.submissions.empty());
    CHECK(rig.memory.Get<GuestTag>(QUEUE).serial == tag.serial);
    CHECK(rig.recorder.QueueIndex(QUEUE) == index);
}

TEST_CASE("nvn hle queue: nvnQueueGetTotalMemoryUsed aliases answer zero",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    const GuestTag tag = rig.memory.Get<GuestTag>(QUEUE);
    for (const char* name : {"nvnQueueGetTotalCommandMemoryUsed",
                             "nvnQueueGetTotalControlMemoryUsed",
                             "nvnQueueGetTotalComputeMemoryUsed",
                             "nvnQueueGetTotalRayTracingMemoryUsed"}) {
        CHECK(rig.Call(name, {Rig::I(QUEUE)}) == 0);
    }
    CHECK(rig.sink.submissions.empty());
    CHECK(rig.memory.Get<GuestTag>(QUEUE).serial == tag.serial);
}

TEST_CASE("nvn hle queue: nvnQueueFlush is a no-op", "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    const GuestTag tag = rig.memory.Get<GuestTag>(QUEUE);
    const u64 last = rig.recorder.LastSeq();
    CHECK(rig.Call("nvnQueueFlush", {Rig::I(QUEUE)}) == QUEUE);
    CHECK(rig.recorder.LastSeq() == last);
    CHECK(rig.sink.submissions.empty());
    CHECK(rig.memory.Get<GuestTag>(QUEUE).serial == tag.serial);
}

TEST_CASE("nvn hle queue: nvnQueueSetDebugLabel is a no-op", "[nvn][hle][hle-queue]") {
    Rig rig;
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    const GuestTag tag = rig.memory.Get<GuestTag>(QUEUE);
    const auto index = rig.recorder.QueueIndex(QUEUE);
    CHECK(rig.Call("nvnQueueSetDebugLabel", {Rig::I(QUEUE), Rig::I(LABEL)}) == QUEUE);
    CHECK(rig.sink.submissions.empty());
    CHECK(rig.runtime.presents.load() == 0);
    CHECK(rig.memory.Get<GuestTag>(QUEUE).serial == tag.serial);
    CHECK(rig.recorder.QueueIndex(QUEUE) == index);
}

TEST_CASE("nvn hle queue: nvnQueueAcquireTexture hands out window slots and reports failure",
          "[nvn][hle][hle-queue]") {
    Rig rig;
    MakeWindow(rig, 2);
    const u64 index = Rig::SCRATCH + 0x100;
    rig.memory.Put<s32>(index, -1);
    CHECK(rig.Call("nvnQueueAcquireTexture",
                   {Rig::I(0xDEAD), Rig::I(Rig::Obj(99)), Rig::I(index)}) == 1);
    CHECK(rig.memory.Get<s32>(index) == -1);
    CHECK(rig.runtime.windows.at(WINDOW).acquired_mask == 0);

    CHECK(rig.Call("nvnQueueAcquireTexture",
                   {Rig::I(0xDEAD), Rig::I(WINDOW), Rig::I(index)}) == 0);
    CHECK(rig.memory.Get<s32>(index) == 0);
    CHECK(rig.runtime.windows.at(WINDOW).acquired_mask == 1);
    CHECK(rig.Call("nvnQueueAcquireTexture",
                   {Rig::I(QUEUE), Rig::I(WINDOW), Rig::I(index)}) == 0);
    CHECK(rig.memory.Get<s32>(index) == 1);
    CHECK(rig.runtime.windows.at(WINDOW).acquired_mask == 3);
}
