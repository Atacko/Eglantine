// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <optional>
#include <span>
#include <string>

#include "common/common_types.h"
#include "video_core/nvn/sink.h"
#include "video_core/surface.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn::DiagTextures {

struct Use {
    s32 stage{-1};
    s32 slot{-1};
    s32 nvn_format{};
    u32 width{};
    u32 height{};
    u32 depth{};
    u32 levels{};
    u32 layers{};
    u64 address{};
    const VideoCommon::Nvn::SamplerDesc* sampler{};
    std::string note;
};

struct Job {
    u32 epoch{};
    u32 slot{};
    bool capture{false};
};

struct Readback {
    u32 epoch{};
    u32 slot{};
    VkFormat format{};
    VkImageAspectFlags aspect{};
    u32 width{};
    u32 height{};
    bool bcn{false};
    VideoCore::Surface::PixelFormat pixel_format{};
    bool luminance{false};
};

bool BeginDraw();
[[nodiscard]] Job Note(const Use& use);
void EndDraw();
void Skip(const Job& job, const std::string& reason);
void Complete(const Readback& readback, std::span<const u8> pixels);

[[nodiscard]] std::string NvnFormatName(s32 format);

}
