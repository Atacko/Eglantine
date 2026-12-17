// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/hdr.h"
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
constexpr u64 WINDOW2 = Rig::Obj(7);
constexpr u64 LABEL = Rig::SCRATCH + 0x100;
constexpr u64 OUT = Rig::SCRATCH + 0x200;
constexpr u64 TEXTURES = Rig::SCRATCH + 0x400;

struct HdrReset {
    HdrReset() {
        Common::Hdr::ResetState();
    }
    ~HdrReset() {
        Common::Hdr::ResetState();
    }
    HdrReset(const HdrReset&) = delete;
    HdrReset& operator=(const HdrReset&) = delete;
};

TextureDesc WindowTextureDesc() {
    TextureDesc desc{};
    desc.target = 1;
    desc.format = 0x25;
    desc.width = 1280;
    desc.height = 720;
    desc.depth = 1;
    desc.levels = 1;
    return desc;
}

void MakeWindow(Rig& rig, u32 count, u32 active = 0, u32 color_space = 0, u64 native = 0) {
    REQUIRE(rig.recorder.MemoryPoolInitialize(POOL, Rig::STORAGE, Rig::STORAGE_SIZE, 0));
    rig.Call("nvnQueueBuilderSetDefaults", {Rig::I(BUILDER)});
    REQUIRE(rig.Call("nvnQueueInitialize", {Rig::I(QUEUE), Rig::I(BUILDER)}) == 1);
    for (u32 i = 0; i < count; ++i) {
        const u64 texture = Rig::Obj(20 + i);
        REQUIRE(rig.recorder.TextureInitialize(texture, WindowTextureDesc(), POOL,
                                               0x10000ull * i));
        rig.memory.Put<u64>(TEXTURES + 8 * i, texture);
    }
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    if (active != 0) {
        rig.Call("nvnWindowBuilderSetNumActiveTextures", {Rig::I(BUILDER), Rig::I(active)});
    }
    if (color_space != 0) {
        rig.Call("nvnWindowBuilderSetColorSpace", {Rig::I(BUILDER), Rig::I(color_space)});
    }
    if (native != 0) {
        rig.Call("nvnWindowBuilderSetNativeWindow", {Rig::I(BUILDER), Rig::I(native)});
    }
    rig.Call("nvnWindowBuilderSetTextures",
             {Rig::I(BUILDER), Rig::I(count), Rig::I(TEXTURES)});
    REQUIRE(rig.Call("nvnWindowInitialize", {Rig::I(WINDOW), Rig::I(BUILDER)}) == 1);
}

u64 CallWithStack(Rig& rig, const std::string& name, const std::vector<u64>& args) {
    const auto& handlers = rig.registry.Handlers();
    const auto it = handlers.find(name);
    REQUIRE(it != handlers.end());
    Kernel::Svc::ThreadContext ctx{};
    for (size_t i = 0; i < args.size(); ++i) {
        if (i < 8) {
            ctx.r[i] = args[i];
        } else {
            rig.memory.Put<u64>(Rig::SCRATCH + 0x8000 + 8 * (i - 8), args[i]);
        }
    }
    ctx.sp = Rig::SCRATCH + 0x8000;
    rig.runtime.Run(ctx, rig.memory, rig.recorder, it->second);
    return ctx.r[0];
}

std::array<f32, 10> ReadDisplayMetadata(Rig& rig, u64 window) {
    std::vector<u64> args;
    args.push_back(window);
    for (size_t i = 0; i < 10; ++i) {
        args.push_back(OUT + 0x80 + 4 * i);
    }
    CallWithStack(rig, "nvnWindowGetHdrDisplayMetadata", args);
    return rig.memory.Get<std::array<f32, 10>>(OUT + 0x80);
}

void SetWindowDisplayMetadata(Rig& rig, u64 window, const std::array<f32, 10>& values) {
    rig.memory.Put<f32>(Rig::SCRATCH + 0x8000, values[8]);
    rig.memory.Put<f32>(Rig::SCRATCH + 0x8008, values[9]);
    rig.Call("nvnWindowSetHdrDisplayMetadata",
             {Rig::I(window), Rig::F(values[0]), Rig::F(values[1]), Rig::F(values[2]),
              Rig::F(values[3]), Rig::F(values[4]), Rig::F(values[5]), Rig::F(values[6]),
              Rig::F(values[7])});
}

void SetBuilderDisplayMetadata(Rig& rig, const std::array<f32, 10>& values) {
    rig.memory.Put<f32>(Rig::SCRATCH + 0x8000, values[8]);
    rig.memory.Put<f32>(Rig::SCRATCH + 0x8008, values[9]);
    rig.Call("nvnWindowBuilderSetHdrDisplayMetadata",
             {Rig::I(BUILDER), Rig::F(values[0]), Rig::F(values[1]), Rig::F(values[2]),
              Rig::F(values[3]), Rig::F(values[4]), Rig::F(values[5]), Rig::F(values[6]),
              Rig::F(values[7])});
}

std::array<f32, 10> ReadBuilderDisplayMetadata(Rig& rig) {
    std::vector<u64> args;
    args.push_back(BUILDER);
    for (size_t i = 0; i < 10; ++i) {
        args.push_back(OUT + 4 * i);
    }
    CallWithStack(rig, "nvnWindowBuilderGetHdrDisplayMetadata", args);
    return rig.memory.Get<std::array<f32, 10>>(OUT);
}

}

TEST_CASE("nvn hle window: nvnWindowBuilderGetDevice, nvnWindowBuilderSetDevice, "
          "nvnWindowBuilderGetNativeWindow and nvnWindowBuilderSetNativeWindow round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetDevice", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnWindowBuilderGetNativeWindow", {Rig::I(BUILDER)}) == 0);

    constexpr u64 DEVICE = 0x1122'3344'5566'7788ULL;
    rig.Call("nvnWindowBuilderSetDevice", {Rig::I(BUILDER), Rig::I(DEVICE)});
    CHECK(rig.memory.Get<u64>(BUILDER + 0x08) == DEVICE);
    CHECK(rig.Call("nvnWindowBuilderGetDevice", {Rig::I(BUILDER)}) == DEVICE);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetDevice", {Rig::I(BUILDER)}) == DEVICE);
    rig.Call("nvnWindowBuilderSetDevice", {Rig::I(BUILDER), Rig::I(0)});
    CHECK(rig.Call("nvnWindowBuilderGetDevice", {Rig::I(BUILDER)}) == 0);

    constexpr u64 NATIVE = 0xA1B2'C3D4'E5F6'0718ULL;
    rig.Call("nvnWindowBuilderSetNativeWindow", {Rig::I(BUILDER), Rig::I(NATIVE)});
    CHECK(rig.memory.Get<u64>(BUILDER + 0x18) == NATIVE);
    CHECK(rig.Call("nvnWindowBuilderGetNativeWindow", {Rig::I(BUILDER)}) == NATIVE);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetNativeWindow", {Rig::I(BUILDER)}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowBuilderSetTextures, nvnWindowBuilderGetNumTextures and "
          "nvnWindowBuilderGetTexture",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetNumTextures", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(0)}) == 0);

    rig.memory.Put<u64>(TEXTURES, 0x1111'2222'3333'4444ULL);
    rig.memory.Put<u64>(TEXTURES + 8, 0x5555'6666'7777'8888ULL);
    rig.memory.Put<u64>(TEXTURES + 16, 0x9999'AAAA'BBBB'CCCCULL);
    rig.Call("nvnWindowBuilderSetTextures",
             {Rig::I(BUILDER), Rig::I(3), Rig::I(TEXTURES)});
    CHECK(rig.memory.Get<s32>(BUILDER + 0x10) == 3);
    CHECK(rig.memory.Get<u64>(BUILDER + 0x28) == TEXTURES);
    CHECK(rig.Call("nvnWindowBuilderGetNumTextures", {Rig::I(BUILDER)}) == 3);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(0)}) ==
          0x1111'2222'3333'4444ULL);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(2)}) ==
          0x9999'AAAA'BBBB'CCCCULL);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(3)}) == 0);
    CHECK(rig.Call("nvnWindowBuilderGetTexture",
                   {Rig::I(BUILDER), Rig::I(0xFFFF'FFFFull)}) == 0);

    rig.Call("nvnWindowBuilderSetTextures",
             {Rig::I(BUILDER), Rig::I(2), Rig::I(TEXTURES + 8)});
    CHECK(rig.Call("nvnWindowBuilderGetNumTextures", {Rig::I(BUILDER)}) == 2);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(0)}) ==
          0x5555'6666'7777'8888ULL);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetNumTextures", {Rig::I(BUILDER)}) == 0);
    CHECK(rig.Call("nvnWindowBuilderGetTexture", {Rig::I(BUILDER), Rig::I(0)}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowBuilderGetPresentInterval and "
          "nvnWindowBuilderSetPresentInterval round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetPresentInterval", {Rig::I(BUILDER)}) == 1);
    rig.Call("nvnWindowBuilderSetPresentInterval", {Rig::I(BUILDER), Rig::I(3)});
    CHECK(rig.memory.Get<u32>(BUILDER + 0x20) == 2);
    CHECK(rig.Call("nvnWindowBuilderGetPresentInterval", {Rig::I(BUILDER)}) == 3);
    rig.Call("nvnWindowBuilderSetPresentInterval", {Rig::I(BUILDER), Rig::I(0)});
    CHECK(rig.Call("nvnWindowBuilderGetPresentInterval", {Rig::I(BUILDER)}) == 0);
    rig.Call("nvnWindowBuilderSetPresentInterval", {Rig::I(BUILDER), Rig::I(1)});
    CHECK(rig.Call("nvnWindowBuilderGetPresentInterval", {Rig::I(BUILDER)}) == 1);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetPresentInterval", {Rig::I(BUILDER)}) == 1);
}

TEST_CASE("nvn hle window: nvnWindowBuilderGetNumActiveTextures and "
          "nvnWindowBuilderSetNumActiveTextures round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetNumActiveTextures", {Rig::I(BUILDER)}) == 0);
    rig.Call("nvnWindowBuilderSetNumActiveTextures", {Rig::I(BUILDER), Rig::I(2)});
    CHECK(rig.memory.Get<u32>(BUILDER + 0x14) == 2);
    CHECK(rig.Call("nvnWindowBuilderGetNumActiveTextures", {Rig::I(BUILDER)}) == 2);
    rig.Call("nvnWindowBuilderSetNumActiveTextures", {Rig::I(BUILDER), Rig::I(5)});
    CHECK(rig.Call("nvnWindowBuilderGetNumActiveTextures", {Rig::I(BUILDER)}) == 5);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetNumActiveTextures", {Rig::I(BUILDER)}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowBuilderGetColorSpace and nvnWindowBuilderSetColorSpace "
          "round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetColorSpace", {Rig::I(BUILDER)}) == 0);
    rig.Call("nvnWindowBuilderSetColorSpace", {Rig::I(BUILDER), Rig::I(1)});
    CHECK(rig.memory.Get<u32>(BUILDER + 0x24) == 1);
    CHECK(rig.Call("nvnWindowBuilderGetColorSpace", {Rig::I(BUILDER)}) == 1);
    rig.Call("nvnWindowBuilderSetColorSpace", {Rig::I(BUILDER), Rig::I(0x40)});
    CHECK(rig.Call("nvnWindowBuilderGetColorSpace", {Rig::I(BUILDER)}) == 0x40);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(rig.Call("nvnWindowBuilderGetColorSpace", {Rig::I(BUILDER)}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowBuilderGetHdrContentMetadata and "
          "nvnWindowBuilderSetHdrContentMetadata round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnWindowBuilderGetHdrContentMetadata",
             {Rig::I(BUILDER), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<f32>(OUT) == 200.0f);
    CHECK(rig.memory.Get<f32>(OUT + 4) == 60.0f);
    rig.Call("nvnWindowBuilderSetHdrContentMetadata",
             {Rig::I(BUILDER), Rig::F(1500.0f), Rig::F(450.0f)});
    CHECK(rig.memory.Get<f32>(BUILDER + 0x58) == 1500.0f);
    CHECK(rig.memory.Get<f32>(BUILDER + 0x5C) == 450.0f);
    rig.memory.Put<std::array<f32, 2>>(OUT, {0, 0});
    rig.Call("nvnWindowBuilderGetHdrContentMetadata",
             {Rig::I(BUILDER), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<std::array<f32, 2>>(OUT) == std::array<f32, 2>{1500.0f, 450.0f});
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    rig.Call("nvnWindowBuilderGetHdrContentMetadata",
             {Rig::I(BUILDER), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<std::array<f32, 2>>(OUT) == std::array<f32, 2>{200.0f, 60.0f});
}

TEST_CASE("nvn hle window: nvnWindowBuilderGetHdrDisplayMetadata and "
          "nvnWindowBuilderSetHdrDisplayMetadata round trip",
          "[nvn][hle][hle-window]") {
    Rig rig;
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    const std::array<f32, 10> defaults{0.64f,  0.33f,   0.30f,   0.60f,   0.15f,
                                       0.06f,  0.3127f, 0.3290f, 0.03f,   1000.0f};
    CHECK(ReadBuilderDisplayMetadata(rig) == defaults);
    std::array<f32, 10> values{0.11f, 0.22f, 0.33f, 0.44f, 0.55f,
                               0.66f, 0.77f, 0.88f, 0.99f, 1500.0f};
    SetBuilderDisplayMetadata(rig, values);
    CHECK(rig.memory.Get<std::array<f32, 10>>(BUILDER + 0x30) == values);
    CHECK(ReadBuilderDisplayMetadata(rig) == values);
    rig.Call("nvnWindowBuilderSetDefaults", {Rig::I(BUILDER)});
    CHECK(ReadBuilderDisplayMetadata(rig) == defaults);
}

TEST_CASE("nvn hle window: nvnWindowSetNumActiveTextures and nvnWindowGetNumActiveTextures",
          "[nvn][hle][hle-window]") {
    Rig rig;
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 0);
    MakeWindow(rig, 3);
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 3);
    rig.Call("nvnWindowSetNumActiveTextures", {Rig::I(WINDOW), Rig::I(2)});
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 2);
    rig.Call("nvnWindowSetNumActiveTextures", {Rig::I(WINDOW), Rig::I(0)});
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 2);
    rig.Call("nvnWindowSetNumActiveTextures", {Rig::I(WINDOW), Rig::I(4)});
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 2);
    rig.Call("nvnWindowSetNumActiveTextures", {Rig::I(WINDOW), Rig::I(1)});
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW)}) == 1);
    rig.Call("nvnWindowSetNumActiveTextures", {Rig::I(Rig::Obj(99)), Rig::I(2)});
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(Rig::Obj(99))}) == 0);

    rig.Call("nvnWindowBuilderSetNumActiveTextures", {Rig::I(BUILDER), Rig::I(2)});
    REQUIRE(rig.Call("nvnWindowInitialize", {Rig::I(WINDOW2), Rig::I(BUILDER)}) == 1);
    CHECK(rig.Call("nvnWindowGetNumActiveTextures", {Rig::I(WINDOW2)}) == 2);
}

TEST_CASE("nvn hle window: nvnWindowGetNativeWindow returns the builder's native window",
          "[nvn][hle][hle-window]") {
    Rig rig;
    CHECK(rig.Call("nvnWindowGetNativeWindow", {Rig::I(WINDOW)}) == 0);
    constexpr u64 NATIVE = 0x1122'3344'5566'7788ULL;
    MakeWindow(rig, 2, 0, 0, NATIVE);
    CHECK(rig.Call("nvnWindowGetNativeWindow", {Rig::I(WINDOW)}) == NATIVE);
    rig.Call("nvnWindowBuilderSetNativeWindow", {Rig::I(BUILDER), Rig::I(0)});
    REQUIRE(rig.Call("nvnWindowInitialize", {Rig::I(WINDOW2), Rig::I(BUILDER)}) == 1);
    CHECK(rig.Call("nvnWindowGetNativeWindow", {Rig::I(WINDOW2)}) == 0);
    CHECK(rig.Call("nvnWindowGetNativeWindow", {Rig::I(Rig::Obj(99))}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowSetHdrContentMetadata, nvnWindowGetHdrContentMetadata, "
          "nvnWindowSetHdrDisplayMetadata and nvnWindowGetHdrDisplayMetadata",
          "[nvn][hle][hle-window]") {
    HdrReset reset;
    Rig rig;
    MakeWindow(rig, 1, 0, 1);
    rig.Call("nvnWindowGetHdrContentMetadata",
             {Rig::I(WINDOW), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<std::array<f32, 2>>(OUT) == std::array<f32, 2>{200.0f, 60.0f});
    const std::array<f32, 10> defaults{0.64f,  0.33f,   0.30f,   0.60f,   0.15f,
                                       0.06f,  0.3127f, 0.3290f, 0.03f,   1000.0f};
    CHECK(ReadDisplayMetadata(rig, WINDOW) == defaults);

    Common::Hdr::GuestRequest request = Common::Hdr::GetGuestRequest();
    CHECK(request.encoding == Common::Hdr::Encoding::Pq2020);
    CHECK(request.has_metadata);
    CHECK(request.metadata.max_content_light_level == 200.0f);
    CHECK(request.metadata.max_frame_average_light_level == 60.0f);

    rig.Call("nvnWindowSetHdrContentMetadata",
             {Rig::I(WINDOW), Rig::F(900.0f), Rig::F(450.0f)});
    CHECK(rig.memory.Get<f32>(WINDOW + 0x60) == 900.0f);
    CHECK(rig.memory.Get<f32>(WINDOW + 0x64) == 450.0f);
    rig.memory.Put<std::array<f32, 2>>(OUT, {0, 0});
    rig.Call("nvnWindowGetHdrContentMetadata",
             {Rig::I(WINDOW), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<std::array<f32, 2>>(OUT) == std::array<f32, 2>{900.0f, 450.0f});
    CHECK(rig.runtime.guest_request_producer == WINDOW);
    request = Common::Hdr::GetGuestRequest();
    CHECK(request.encoding == Common::Hdr::Encoding::Pq2020);
    CHECK(request.has_metadata);
    CHECK(request.metadata.max_content_light_level == 900.0f);
    CHECK(request.metadata.max_frame_average_light_level == 450.0f);
    CHECK(request.metadata.display_primary_red == std::array<f32, 2>{0.64f, 0.33f});

    const std::array<f32, 10> updated{0.11f, 0.22f, 0.33f, 0.44f, 0.55f,
                                      0.66f, 0.77f, 0.88f, 0.99f, 1500.0f};
    SetWindowDisplayMetadata(rig, WINDOW, updated);
    CHECK(rig.memory.Get<std::array<f32, 10>>(WINDOW + 0x38) == updated);
    CHECK(ReadDisplayMetadata(rig, WINDOW) == updated);
    rig.Call("nvnWindowGetHdrContentMetadata",
             {Rig::I(WINDOW), Rig::I(OUT), Rig::I(OUT + 4)});
    CHECK(rig.memory.Get<std::array<f32, 2>>(OUT) == std::array<f32, 2>{900.0f, 450.0f});
    request = Common::Hdr::GetGuestRequest();
    CHECK(request.encoding == Common::Hdr::Encoding::Pq2020);
    CHECK(request.has_metadata);
    CHECK(request.metadata.display_primary_red == std::array<f32, 2>{0.11f, 0.22f});
    CHECK(request.metadata.display_primary_green == std::array<f32, 2>{0.33f, 0.44f});
    CHECK(request.metadata.display_primary_blue == std::array<f32, 2>{0.55f, 0.66f});
    CHECK(request.metadata.white_point == std::array<f32, 2>{0.77f, 0.88f});
    CHECK(request.metadata.min_luminance == 0.99f);
    CHECK(request.metadata.max_luminance == 1500.0f);
    CHECK(request.metadata.max_content_light_level == 900.0f);
    CHECK(request.metadata.max_frame_average_light_level == 450.0f);
}

TEST_CASE("nvn hle window: nvnWindowFinalize removes the window and its HDR request",
          "[nvn][hle][hle-window]") {
    HdrReset reset;
    Rig rig;
    MakeWindow(rig, 2, 0, 1);
    rig.Call("nvnWindowSetHdrContentMetadata",
             {Rig::I(WINDOW), Rig::F(800.0f), Rig::F(400.0f)});
    REQUIRE(rig.runtime.windows.contains(WINDOW));
    REQUIRE(rig.runtime.guest_request_producer == WINDOW);
    CHECK(Common::Hdr::GetGuestRequest().has_metadata);
    CHECK(rig.memory.Get<GuestTag>(WINDOW).magic == GUEST_TAG_MAGIC);
    CHECK(rig.memory.Get<GuestTag>(WINDOW).kind == static_cast<u32>(ObjectKind::Window));

    rig.Call("nvnWindowFinalize", {Rig::I(WINDOW)});
    CHECK_FALSE(rig.runtime.windows.contains(WINDOW));
    CHECK(rig.runtime.guest_request_producer == 0);
    CHECK_FALSE(Common::Hdr::GetGuestRequest().has_metadata);
    CHECK(rig.memory.Get<GuestTag>(WINDOW).magic != GUEST_TAG_MAGIC);
    CHECK(rig.Call("nvnWindowGetNumTextures", {Rig::I(WINDOW)}) == 0);
}

TEST_CASE("nvn hle window: nvnWindowSetDebugLabel is a no-op", "[nvn][hle][hle-window]") {
    Rig rig;
    MakeWindow(rig, 2, 0, 1);
    const auto state = rig.runtime.windows.at(WINDOW);
    const size_t submissions = rig.sink.submissions.size();
    const size_t presents = rig.sink.presents.size();
    CHECK(rig.Call("nvnWindowSetDebugLabel", {Rig::I(WINDOW), Rig::I(LABEL)}) == WINDOW);
    const auto& after = rig.runtime.windows.at(WINDOW);
    CHECK(after.count == state.count);
    CHECK(after.active_count == state.active_count);
    CHECK(after.native_window == state.native_window);
    CHECK(after.color_space == state.color_space);
    CHECK(after.present_interval == state.present_interval);
    CHECK(rig.sink.submissions.size() == submissions);
    CHECK(rig.sink.presents.size() == presents);
    CHECK(rig.memory.Get<GuestTag>(WINDOW).magic == GUEST_TAG_MAGIC);
}
