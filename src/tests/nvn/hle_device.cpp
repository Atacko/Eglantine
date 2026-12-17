// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <initializer_list>

#include <catch2/catch_test_macros.hpp>

#include "tests/nvn/hle_rig.h"
#include "video_core/nvn/guest_memory.h"

using namespace NvnHleTest;
using VideoCommon::Nvn::GuestTag;
using VideoCommon::Nvn::GUEST_TAG_MAGIC;
using VideoCommon::Nvn::ObjectKind;

namespace {

constexpr u64 DEVICE = Rig::Obj(2);
constexpr u64 BUILDER = Rig::Obj(4);
constexpr u64 LABEL = Rig::SCRATCH + 0x400;

void InitDevice(Rig& rig, u32 flags = 0x1234) {
    rig.memory.Put(BUILDER, std::array<u64, 4>{});
    rig.Call("nvnDeviceBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnDeviceBuilderSetFlags", {Rig::I(BUILDER), Rig::I(flags)});
    REQUIRE(rig.Call("nvnDeviceInitialize", {Rig::I(DEVICE), Rig::I(BUILDER)}) == 1);
}

void SnapshotDevice(Rig& rig, u32& flags, s32& origin, s32& depth, u32& domain) {
    flags = rig.runtime.device.flags.load();
    origin = rig.runtime.device.window_origin_mode.load();
    depth = rig.runtime.device.depth_mode.load();
    domain = rig.runtime.next_debug_domain_id.load();
}

}

TEST_CASE("nvn hle device: nvInitializeGraphics and nvFinalizeGraphics record the NVN pool size",
          "[nvn][hle][hle-device]") {
    Rig rig;
    CHECK_FALSE(rig.runtime.nv_initialized.load());
    CHECK(rig.runtime.nv_pool_size.load() == 0);
    const auto init = rig.Invoke("_ZN2nv18InitializeGraphicsEPvm",
                                 {Rig::I(0x2000'0000), Rig::I(0x1000'0000)});
    CHECK(rig.runtime.nv_initialized.load());
    CHECK(rig.runtime.nv_pool_size.load() == 0x1000'0000);
    CHECK(init.r[0] == 0x2000'0000);
    CHECK(init.r[1] == 0x1000'0000);

    const auto fin = rig.Invoke("_ZN2nv16FinalizeGraphicsEv");
    CHECK_FALSE(rig.runtime.nv_initialized.load());
    CHECK(rig.runtime.nv_pool_size.load() == 0);
    CHECK(fin.r[0] == 0);

    const auto again = rig.Invoke("_ZN2nv18InitializeGraphicsEPvm",
                                  {Rig::I(0x3000'0000), Rig::I(0x2000'0000)});
    CHECK(rig.runtime.nv_initialized.load());
    CHECK(rig.runtime.nv_pool_size.load() == 0x2000'0000);
    CHECK(again.r[0] == 0x3000'0000);
    rig.Call("_ZN2nv16FinalizeGraphicsEv");
    CHECK_FALSE(rig.runtime.nv_initialized.load());
}

TEST_CASE("nvn hle device: nvnDeviceFinalize clears the device tag and allows reinitialize",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0x4321);
    GuestTag tag = rig.memory.Get<GuestTag>(DEVICE);
    CHECK(tag.magic == GUEST_TAG_MAGIC);
    CHECK(tag.kind == static_cast<u32>(ObjectKind::Device));
    rig.Call("nvnDeviceFinalize", {Rig::I(DEVICE)});
    tag = rig.memory.Get<GuestTag>(DEVICE);
    CHECK(tag.magic != GUEST_TAG_MAGIC);
    CHECK(rig.Call("nvnDeviceInitialize", {Rig::I(DEVICE), Rig::I(BUILDER)}) == 1);
    tag = rig.memory.Get<GuestTag>(DEVICE);
    CHECK(tag.magic == GUEST_TAG_MAGIC);
    CHECK(tag.kind == static_cast<u32>(ObjectKind::Device));
    CHECK(rig.Call("nvnDeviceGetFlags", {Rig::I(DEVICE)}) == 0x4321);
}

TEST_CASE("nvn hle device: nvnDeviceGenerateDebugDomainId increments the domain counter",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig);
    rig.runtime.next_debug_domain_id = 7;
    CHECK(rig.Call("nvnDeviceGenerateDebugDomainId", {Rig::I(DEVICE)}) == 7);
    CHECK(rig.Call("nvnDeviceGenerateDebugDomainId", {Rig::I(DEVICE)}) == 8);
    CHECK(rig.Call("nvnDeviceGenerateDebugDomainId", {Rig::I(DEVICE)}) == 9);
    CHECK(rig.runtime.next_debug_domain_id.load() == 10);
}

TEST_CASE("nvn hle device: nvnDeviceIsExternalDebuggerAttached answers false and keeps state",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0x55);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    rig.runtime.device.window_origin_mode = 1;
    rig.runtime.device.depth_mode = 1;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    const size_t submissions = rig.sink.submissions.size();
    CHECK(rig.Call("nvnDeviceIsExternalDebuggerAttached", {Rig::I(DEVICE)}) == 0);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.runtime.device.window_origin_mode.load() == origin);
    CHECK(rig.runtime.device.depth_mode.load() == depth);
    CHECK(rig.runtime.next_debug_domain_id.load() == domain);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.size() == submissions);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
}

TEST_CASE("nvn hle device: nvnDeviceRegisterFastClear returns true for every colour type",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig);
    for (const char* name : {"nvnDeviceRegisterFastClearColor",
                             "nvnDeviceRegisterFastClearColori",
                             "nvnDeviceRegisterFastClearColorui",
                             "nvnDeviceRegisterFastClearDepth",
                             "nvnDeviceRegisterFastClearStencil"}) {
        CHECK(rig.Call(name, {Rig::I(DEVICE), Rig::I(1)}) == 1);
    }
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == 0x1234);
    CHECK(rig.sink.pools.empty());
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnDeviceRegisterFastClearIndex returns zero for every colour type",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig);
    for (const char* name : {"nvnDeviceRegisterFastClearColorIndex",
                             "nvnDeviceRegisterFastClearColoriIndex",
                             "nvnDeviceRegisterFastClearColoruiIndex",
                             "nvnDeviceRegisterFastClearDepthIndex",
                             "nvnDeviceRegisterFastClearStencilIndex"}) {
        CHECK(rig.Call(name, {Rig::I(DEVICE), Rig::I(1)}) == 0);
    }
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.sink.pools.empty());
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnDeviceSetDebugLabel is a no-op", "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0x77);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    CHECK(rig.Call("nvnDeviceSetDebugLabel", {Rig::I(DEVICE), Rig::I(LABEL)}) == DEVICE);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.runtime.device.window_origin_mode.load() == origin);
    CHECK(rig.runtime.device.depth_mode.load() == depth);
    CHECK(rig.runtime.next_debug_domain_id.load() == domain);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnDeviceApplyDeferredFinalizes is a no-op", "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0x88);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    CHECK(rig.Call("nvnDeviceApplyDeferredFinalizes", {Rig::I(DEVICE), Rig::I(4)}) == DEVICE);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnDeviceFinalizeCommandHandle is a no-op", "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0x99);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    CHECK(rig.Call("nvnDeviceFinalizeCommandHandle", {Rig::I(DEVICE), Rig::I(0x1234)}) == DEVICE);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnDeviceSetIntermediateShaderCache is a no-op",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0xAA);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    CHECK(rig.Call("nvnDeviceSetIntermediateShaderCache", {Rig::I(DEVICE), Rig::I(0x1234)}) ==
          DEVICE);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.empty());
}

TEST_CASE("nvn hle device: nvnSetExternalDebuggerEnabledNVX is a no-op",
          "[nvn][hle][hle-device]") {
    Rig rig;
    InitDevice(rig, 0xBB);
    u32 flags = 0;
    s32 origin = 0;
    s32 depth = 0;
    u32 domain = 0;
    SnapshotDevice(rig, flags, origin, depth, domain);
    const size_t pools = rig.sink.pools.size();
    CHECK(rig.Call("nvnSetExternalDebuggerEnabledNVX", {Rig::I(DEVICE), Rig::I(1)}) == DEVICE);
    CHECK(rig.memory.Get<GuestTag>(DEVICE).magic == GUEST_TAG_MAGIC);
    CHECK(rig.runtime.device.flags.load() == flags);
    CHECK(rig.sink.pools.size() == pools);
    CHECK(rig.sink.submissions.empty());
}
