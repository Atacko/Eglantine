// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <memory>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/scope_exit.h"
#include "common/settings.h"
#include "tests/nvn/vulkan_fixture.h"
#include "video_core/renderer_vulkan/nvn/nvn_features.h"
#include "video_core/renderer_vulkan/nvn/nvn_frame_gen.h"
#include "video_core/renderer_vulkan/present/pass_recorder.h"
#include "video_core/renderer_vulkan/vk_present_manager.h"
#include "video_core/vulkan_common/vulkan_memory_allocator.h"

namespace {

using Vulkan::Nvn::ClassifyPresentFrameGen;
using Vulkan::Nvn::FrameGenTypeName;
using Vulkan::Nvn::FrameGenTypeSupported;
using Vulkan::Nvn::NotAppliedWarning;
using Vulkan::Nvn::PresentFrameGenAction;
using Vulkan::Nvn::PresentFrameNeedsStorage;
using Vulkan::Nvn::PresentRecording;
using Settings::FrameGenType;

constexpr std::array<FrameGenType, 2> Types{FrameGenType::Lsfg, FrameGenType::Fsr3};

}

TEST_CASE("NVN frame gen: the support gate classifies every frame generation type",
          "[nvn][frame-gen]") {
    for (const FrameGenType type : Types) {
        INFO("type " << FrameGenTypeName(type));
        CHECK_FALSE(FrameGenTypeSupported(type));
        CHECK(ClassifyPresentFrameGen(false, type) == PresentFrameGenAction::Off);
        CHECK(ClassifyPresentFrameGen(true, type) == PresentFrameGenAction::NotApplied);
        CHECK(PresentFrameNeedsStorage(false, false, type) == false);
        CHECK(PresentFrameNeedsStorage(true, false, type) == true);
        CHECK(PresentFrameNeedsStorage(false, true, type) == FrameGenTypeSupported(type));
        CHECK(PresentFrameNeedsStorage(true, true, type) == true);
    }
    CHECK(ClassifyPresentFrameGen(true, static_cast<FrameGenType>(7)) ==
          PresentFrameGenAction::NotApplied);
    CHECK(ClassifyPresentFrameGen(false, static_cast<FrameGenType>(7)) ==
          PresentFrameGenAction::Off);
}

TEST_CASE("NVN frame gen: type names cover both backends", "[nvn][frame-gen]") {
    CHECK(std::string_view{FrameGenTypeName(FrameGenType::Lsfg)} == "Lsfg");
    CHECK(std::string_view{FrameGenTypeName(FrameGenType::Fsr3)} == "Fsr3");
    CHECK(std::string_view{FrameGenTypeName(static_cast<FrameGenType>(99))} == "unknown");
}

TEST_CASE("NVN frame gen: the not-applied warning fires once per type", "[nvn][frame-gen]") {
    NotAppliedWarning warning;
    CHECK(warning.ShouldWarn(FrameGenType::Lsfg));
    CHECK_FALSE(warning.ShouldWarn(FrameGenType::Lsfg));
    CHECK_FALSE(warning.ShouldWarn(FrameGenType::Lsfg));
    CHECK(warning.ShouldWarn(FrameGenType::Fsr3));
    CHECK_FALSE(warning.ShouldWarn(FrameGenType::Fsr3));
    CHECK(warning.ShouldWarn(FrameGenType::Lsfg));
    CHECK_FALSE(warning.ShouldWarn(FrameGenType::Lsfg));
}

TEST_CASE("NVN frame gen: PresentFrameGen no-ops and generated frames stay zero",
          "[nvn][frame-gen]") {
    auto vulkan = NvnTest::MakeHeadlessVulkan();
    if (!vulkan) {
        SKIP("no Vulkan device");
    }
    const bool saved_enabled = Settings::values.frame_gen.GetValue();
    const FrameGenType saved_type = Settings::values.frame_gen_type.GetValue();
    SCOPE_EXIT {
        Settings::values.frame_gen.SetValue(saved_enabled);
        Settings::values.frame_gen_type.SetValue(saved_type);
    };

    Vulkan::MemoryAllocator allocator{*vulkan->device};
    Vulkan::PassRecorder recorder{Vulkan::PassRecorder::ReplayHooks{}};
    Vulkan::Nvn::PresentFrameGen frame_gen;
    frame_gen.Attach(allocator, recorder);

    Vulkan::Frame frame{};
    PresentRecording recording{};
    recording.seq = 5;
    bool completed = false;
    recording.is_complete = [&completed](u64) { return completed; };
    std::vector<std::shared_ptr<void>> keepalive;
    recording.keepalive = &keepalive;

    for (const bool enabled : {false, true}) {
        for (const FrameGenType type : Types) {
            INFO("enabled " << enabled << " type " << FrameGenTypeName(type));
            Settings::values.frame_gen.SetValue(enabled);
            Settings::values.frame_gen_type.SetValue(type);
            frame_gen.RenderSubmitStart();
            frame_gen.RenderSubmitEnd();
            const size_t extra = frame_gen.Process(*vulkan->device, frame,
                                                   VK_FORMAT_B8G8R8A8_UNORM, {320, 240}, false,
                                                   recording, 3);
            CHECK(extra == 0);
            CHECK_FALSE(completed);
            CHECK(std::string_view{FrameGenTypeName(
                      Settings::values.frame_gen_type.GetValue())} != "unknown");
        }
    }

    frame_gen.RenderSubmitStart();
    frame_gen.RenderSubmitEnd();
    for (size_t generation = 0; generation < 2; ++generation) {
        frame_gen.GenerateInto(*vulkan->device, frame, generation);
        CHECK_FALSE(static_cast<bool>(frame.image));
        CHECK_FALSE(static_cast<bool>(frame.image_view));
        CHECK_FALSE(frame.is_generated);
        CHECK(frame.generation_index == 0);
        CHECK(frame.generation_count == 0);
    }
}
