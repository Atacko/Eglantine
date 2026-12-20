// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/literals.h"
#include "tests/nvn/vulkan_fixture.h"
#include "video_core/nvn/guest_memory.h"
#include "video_core/nvn/record.h"
#include "video_core/nvn/sink.h"
#include "video_core/renderer_vulkan/nvn/nvn_context.h"
#include "video_core/renderer_vulkan/nvn/nvn_game_dlss.h"

namespace {

namespace VC = VideoCommon::Nvn;
using namespace Common::Literals;
using namespace std::chrono_literals;
using NvnTest::HeadlessVulkan;
using NvnTest::MakeHeadlessVulkan;

constexpr u32 NVN_FORMAT_RGBA8 = 0x25;
constexpr u32 POOL_CPU_NO_ACCESS = 1;
constexpr u32 POOL_CPU_CACHED = 4;
constexpr u64 TEXTURE_POOL_VA = 0x1000'0000;
constexpr u64 BUFFER_POOL_VA = 0x2000'0000;

class FakeMemory final : public VC::GuestMemory {
public:
    u8* Add(u64 va, size_t size, size_t alignment = 4096) {
        Region region;
        region.base = va;
        region.size = size;
        region.raw.resize(size + alignment);
        const auto raw = reinterpret_cast<uintptr_t>(region.raw.data());
        region.data = reinterpret_cast<u8*>((raw + alignment - 1) / alignment * alignment);
        std::memset(region.data, 0, size);
        regions.push_back(std::move(region));
        return regions.back().data;
    }
    bool Read(u64 va, void* dst, size_t size) override {
        const u8* source = Find(va, size);
        if (!source) {
            return false;
        }
        std::memcpy(dst, source, size);
        return true;
    }
    bool Write(u64 va, const void* src, size_t size) override {
        u8* target = Find(va, size);
        if (!target) {
            return false;
        }
        std::memcpy(target, src, size);
        return true;
    }
    u8* Pointer(u64 va) override {
        return Find(va, 1);
    }

private:
    struct Region {
        u64 base{};
        size_t size{};
        std::vector<u8> raw;
        u8* data{};
    };
    u8* Find(u64 va, size_t size) {
        for (Region& region : regions) {
            if (va >= region.base && va - region.base <= region.size &&
                size <= region.size - (va - region.base)) {
                return region.data + (va - region.base);
            }
        }
        return nullptr;
    }
    std::vector<Region> regions;
};

template <typename T>
void Push(std::vector<u64>& list, VC::Op op, const T& payload, u16 flags = 0) {
    constexpr size_t words = 1 + (sizeof(T) + 7) / 8;
    const size_t at = list.size();
    list.resize(at + words, 0);
    auto* header = reinterpret_cast<VC::RecordHeader*>(&list[at]);
    header->op = static_cast<u16>(op);
    header->flags = flags;
    header->size = static_cast<u32>(words * 8);
    std::memcpy(&list[at + 1], &payload, sizeof(T));
}

void PushEnd(std::vector<u64>& list) {
    const size_t at = list.size();
    list.resize(at + 1, 0);
    auto* header = reinterpret_cast<VC::RecordHeader*>(&list[at]);
    header->op = static_cast<u16>(VC::Op::End);
    header->size = 8;
}

VC::Submission MakeSubmission(u64 seq, std::vector<u64> list, std::vector<u64> retained) {
    VC::Submission submission{};
    submission.seq = seq;
    submission.queue = 0;
    submission.lists.push_back(std::move(list));
    submission.retained_serials = std::move(retained);
    return submission;
}

VC::TextureDesc MakeTexture(u64 serial, u32 width, u32 height, u64 offset) {
    VC::TextureDesc desc{};
    desc.target = 1;
    desc.format = static_cast<s32>(NVN_FORMAT_RGBA8);
    desc.width = width;
    desc.height = height;
    desc.depth = 1;
    desc.levels = 1;
    desc.serial = serial;
    desc.pool_serial = 1;
    desc.pool_offset = offset;
    return desc;
}

VC::ClearTexturePayload ClearColor(u64 serial, u32 width, u32 height, float r, float g, float b,
                                   float a) {
    VC::ClearTexturePayload clear{};
    clear.texture = {.serial = serial, .level = 0, .layer = 0};
    clear.region = {0, 0, 0, static_cast<s32>(width), static_cast<s32>(height), 1};
    clear.layer_count = 1;
    const float color[4] = {r, g, b, a};
    std::memcpy(clear.color, color, sizeof(color));
    return clear;
}

VC::CopyBufferTexturePayload CopyToBuffer(u64 address, u64 texture, u32 width, u32 height) {
    VC::CopyBufferTexturePayload copy{};
    copy.buffer = address;
    copy.texture = {.serial = texture, .level = 0, .layer = 0};
    copy.region = {0, 0, 0, static_cast<s32>(width), static_cast<s32>(height), 1};
    return copy;
}

VC::EvaluateDlssPayload DlssRequest(u64 input, u64 output, u32 input_width, u32 input_height,
                                    u32 output_width, u32 output_height) {
    VC::EvaluateDlssPayload payload{};
    payload.input.texture = {.serial = input, .level = 0, .layer = 0};
    payload.output.texture = {.serial = output, .level = 0, .layer = 0};
    payload.input_width = static_cast<s32>(input_width);
    payload.input_height = static_cast<s32>(input_height);
    payload.output_width = static_cast<s32>(output_width);
    payload.output_height = static_cast<s32>(output_height);
    payload.motion_scale[0] = 1.0f;
    payload.motion_scale[1] = 1.0f;
    payload.pre_exposure = 1.0f;
    payload.flags = VC::DLSS_FLAG_LDR;
    return payload;
}

struct Rig {
    explicit Rig(HeadlessVulkan& vulkan)
        : context(*vulkan.device, vulkan.submit_mutex, nullptr, {}) {
        memory.Add(TEXTURE_POOL_VA, 1_MiB);
        readback = memory.Add(BUFFER_POOL_VA, 256_KiB);
        std::memset(readback, 0xCD, 256_KiB);
        context.SetGuestMemory(&memory);
        context.CreatePool({.serial = 1, .guest_address = TEXTURE_POOL_VA, .size = 1_MiB,
                            .flags = POOL_CPU_NO_ACCESS});
        context.CreatePool({.serial = 2, .guest_address = BUFFER_POOL_VA, .size = 256_KiB,
                            .flags = POOL_CPU_CACHED});
    }

    std::vector<u8> Run(std::vector<u64> list, std::vector<u64> retained, u32 width, u32 height) {
        PushEnd(list);
        context.Submit(MakeSubmission(++seq, std::move(list), std::move(retained)));
        REQUIRE(context.Wait(seq, 20s));
        const size_t bytes = static_cast<size_t>(width) * height * 4;
        std::vector<u8> output(bytes);
        std::memcpy(output.data(), readback, bytes);
        return output;
    }

    FakeMemory memory;
    Vulkan::Nvn::Context context;
    u8* readback{};
    u64 seq{};
};

bool Near(u8 value, int expected, int tolerance) {
    return std::abs(int(value) - expected) <= tolerance;
}

}

TEST_CASE("NVN game DLSS: a request keeps neutral motion, exposure and defaults",
          "[nvn][game-dlss]") {
    Vulkan::Nvn::GameDlss::Request request{};
    CHECK(request.viewport == 0);
    CHECK(request.frame_index == 0);
    CHECK(request.jitter[0] == 0.0f);
    CHECK(request.jitter[1] == 0.0f);
    CHECK(request.motion_scale[0] == 1.0f);
    CHECK(request.motion_scale[1] == 1.0f);
    CHECK(request.pre_exposure == 1.0f);
    CHECK_FALSE(request.dlaa);
    CHECK_FALSE(request.reset);
    CHECK_FALSE(request.depth_inverted);
    CHECK_FALSE(request.hdr_color);
    CHECK_FALSE(request.auto_exposure);
    CHECK_FALSE(request.motion_vectors_jittered);
    Vulkan::Nvn::GameDlss::Image image{};
    CHECK(image.image == VK_NULL_HANDLE);
    CHECK(image.view == VK_NULL_HANDLE);
    CHECK(image.format == VK_FORMAT_UNDEFINED);
    CHECK(image.usage == VK_IMAGE_USAGE_SAMPLED_BIT);
    CHECK(image.width == 0);
    CHECK(image.height == 0);
    CHECK(image.x == 0);
    CHECK(image.y == 0);
    CHECK(image.rect_width == 0);
    CHECK(image.rect_height == 0);
}

#ifdef EGLANTINE_STREAMLINE
TEST_CASE("NVN game DLSS: Streamline reports unavailable without a runtime", "[nvn][game-dlss]") {
    if (!Vulkan::Nvn::GameDlss::Available()) {
        Vulkan::Nvn::GameDlss::Request request{};
        CHECK_FALSE(Vulkan::Nvn::GameDlss::Evaluate(VK_NULL_HANDLE, request));
        Vulkan::Nvn::GameDlss::FreeViewport(0);
        Vulkan::Nvn::GameDlss::FreeViewport(7);
    } else {
        SKIP("EGLANTINE_STREAMLINE is attached to a live Streamline runtime; Evaluate and "
             "FreeViewport need real device resources and a command buffer");
    }
}
#else
TEST_CASE("NVN game DLSS: Streamline Evaluate and FreeViewport need EGLANTINE_STREAMLINE",
          "[nvn][game-dlss]") {
    SKIP("nvn_game_dlss.cpp is built only with ENABLE_NVIDIA_DLSS (Windows x86_64 with clang-cl or MSVC, "
         "EGLANTINE_STREAMLINE); the Linux test target links no Streamline symbols");
}
#endif

TEST_CASE("NVN game DLSS: DLSS fallback copies an equal-size framebuffer exactly",
          "[nvn][game-dlss]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    Rig rig{*vulkan};
    rig.context.CreateTexture(MakeTexture(10, 4, 4, 0));
    rig.context.CreateTexture(MakeTexture(11, 4, 4, 64_KiB));
    std::vector<u64> list;
    Push(list, VC::Op::ClearTexture, ClearColor(10, 4, 4, 0.9f, 0.2f, 0.1f, 1.0f), 0xF);
    Push(list, VC::Op::ClearTexture, ClearColor(11, 4, 4, 0.0f, 0.0f, 1.0f, 1.0f), 0xF);
    Push(list, VC::Op::EvaluateDlss, DlssRequest(10, 11, 4, 4, 4, 4));
    Push(list, VC::Op::CopyTextureToBuffer, CopyToBuffer(BUFFER_POOL_VA, 11, 4, 4));
    const std::vector<u8> output = rig.Run(std::move(list), {10, 11}, 4, 4);
    for (size_t i = 0; i < output.size(); i += 4) {
        INFO("pixel " << i / 4);
        CHECK(Near(output[i], 230, 2));
        CHECK(Near(output[i + 1], 51, 2));
        CHECK(Near(output[i + 2], 26, 2));
        CHECK(Near(output[i + 3], 255, 1));
    }
    const Vulkan::Nvn::ContextStats stats = rig.context.Stats();
    CHECK(stats.ops_failed == 0);
    CHECK(stats.ops_unsupported == 0);
}

TEST_CASE("NVN game DLSS: DLSS fallback upscales a solid framebuffer to the output extent",
          "[nvn][game-dlss]") {
    auto vulkan = MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    Rig rig{*vulkan};
    rig.context.CreateTexture(MakeTexture(10, 4, 4, 0));
    rig.context.CreateTexture(MakeTexture(11, 8, 8, 64_KiB));
    std::vector<u64> list;
    Push(list, VC::Op::ClearTexture, ClearColor(10, 4, 4, 0.9f, 0.2f, 0.1f, 1.0f), 0xF);
    Push(list, VC::Op::ClearTexture, ClearColor(11, 8, 8, 0.0f, 0.0f, 1.0f, 1.0f), 0xF);
    Push(list, VC::Op::EvaluateDlss, DlssRequest(10, 11, 4, 4, 8, 8));
    Push(list, VC::Op::CopyTextureToBuffer, CopyToBuffer(BUFFER_POOL_VA, 11, 8, 8));
    const std::vector<u8> output = rig.Run(std::move(list), {10, 11}, 8, 8);
    REQUIRE(output.size() == 8u * 8u * 4u);
    for (u32 y = 0; y < 8; ++y) {
        for (u32 x = 0; x < 8; ++x) {
            const size_t at = (static_cast<size_t>(y) * 8 + x) * 4;
            INFO("pixel " << x << "," << y);
            CHECK(Near(output[at], 230, 12));
            CHECK(Near(output[at + 1], 51, 12));
            CHECK(Near(output[at + 2], 26, 12));
            CHECK(Near(output[at + 3], 255, 4));
        }
    }
    const Vulkan::Nvn::ContextStats stats = rig.context.Stats();
    CHECK(stats.ops_failed == 0);
    CHECK(stats.ops_unsupported == 0);
}
