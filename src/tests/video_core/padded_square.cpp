// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <catch2/catch_test_macros.hpp>

#include "video_core/texture_cache/image_base.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/util.h"

namespace {

using VideoCommon::ImageInfo;
using VideoCommon::ImageType;
using VideoCore::Surface::PixelFormat;

ImageInfo Depth(PixelFormat format, u32 width, u32 height) {
    ImageInfo info;
    info.format = format;
    info.type = ImageType::e2D;
    info.size = {width, height, 1};
    info.block = {0, 4, 0};
    return info;
}

}

TEST_CASE("A depth target padded to whole GOBs is a padded square", "[video_core][texture_cache]") {
    REQUIRE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 800, 793)));
    REQUIRE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 1024, 1017)));
    REQUIRE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 144, 129)));
    REQUIRE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D16_UNORM, 800, 793)));
}

TEST_CASE("Other depth targets are not padded squares", "[video_core][texture_cache]") {
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 793, 793)));
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 793, 800)));
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 801, 793)));
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 816, 793)));
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D32_FLOAT, 1920, 1080)));
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(Depth(PixelFormat::D16_UNORM, 816, 793)));

    ImageInfo multisampled = Depth(PixelFormat::D32_FLOAT, 800, 793);
    multisampled.num_samples = 4;
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(multisampled));

    ImageInfo volume = Depth(PixelFormat::D32_FLOAT, 800, 793);
    volume.type = ImageType::e3D;
    REQUIRE_FALSE(VideoCommon::IsPaddedSquare(volume));
}

TEST_CASE("A target padded to whole GOBs is as wide as its clip", "[video_core][texture_cache]") {
    REQUIRE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::R16_FLOAT, 2112, 1179), 2095));
    REQUIRE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::D32_FLOAT, 2096, 1179), 2095));
    REQUIRE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::B10G11R11_FLOAT, 368, 204), 360));
    REQUIRE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::R16_FLOAT, 2112, 1179), 2081));
}

TEST_CASE("A clip that ends before the last GOB column is no padding",
          "[video_core][texture_cache]") {
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::R16_FLOAT, 2112, 1179), 2080));
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::D32_FLOAT, 2096, 1179), 1440));
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::D32_FLOAT, 2096, 1179), 2096));
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::D32_FLOAT, 2096, 1179), 2100));
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(Depth(PixelFormat::D32_FLOAT, 2096, 1179), 0));

    ImageInfo multisampled = Depth(PixelFormat::D32_FLOAT, 2096, 1179);
    multisampled.num_samples = 4;
    REQUIRE_FALSE(VideoCommon::IsPaddedWidth(multisampled, 2095));
}

TEST_CASE("A padded target follows clip changes the RT registers do not make",
          "[video_core][texture_cache]") {
    const ImageInfo target = Depth(PixelFormat::R16_FLOAT, 2112, 1179);
    VideoCommon::RenderTargetClip clip;
    REQUIRE(clip.Update(2112));
    REQUIRE(VideoCommon::PaddedTargetWidth(target, clip.right) == 2112);
    REQUIRE_FALSE(clip.Update(2112));

    REQUIRE(clip.Update(2095));
    REQUIRE(VideoCommon::PaddedTargetWidth(target, clip.right) == 2095);
    REQUIRE_FALSE(clip.Update(2095));

    REQUIRE(clip.Update(2112));
    REQUIRE(VideoCommon::PaddedTargetWidth(target, clip.right) == 2112);

    REQUIRE(clip.Update(1920));
    REQUIRE(VideoCommon::PaddedTargetWidth(target, clip.right) == 2112);
}

TEST_CASE("A blit surface is narrowed only for a forward span into the padding",
          "[video_core][texture_cache]") {
    const ImageInfo surface = Depth(PixelFormat::A8B8G8R8_UNORM, 16, 8);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 0, 8) == 8);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 4, 8) == 8);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 8, 0) == 16);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 16, 8) == 16);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 8, 8) == 16);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, -4, 8) == 16);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 0, 16) == 16);
    REQUIRE(VideoCommon::PaddedBlitWidth(surface, 0, 20) == 16);
}

TEST_CASE("Padded blit matching requires the selected mip's GOB layout",
          "[video_core][texture_cache]") {
    using VideoCommon::FindSubresource;
    using VideoCommon::ImageBase;
    using VideoCommon::RelaxedOptions;
    constexpr GPUVAddr address = 0x10000;
    ImageInfo parent = Depth(PixelFormat::A8B8G8R8_UNORM, 64, 80);
    parent.resources.levels = 2;
    const ImageBase cached(parent, address, 0);
    const GPUVAddr mip_address = address + cached.mip_level_offsets[1];

    ImageInfo surface = Depth(parent.format, 32, 40);
    surface.block.height = 3;
    const auto match = FindSubresource(surface, cached, mip_address,
                                       RelaxedOptions::RequireBlockLayout, false, true);
    REQUIRE(match);
    REQUIRE(match->level == 1);

    surface.block.height = 0;
    REQUIRE(FindSubresource(surface, cached, mip_address, RelaxedOptions{}, false, true));
    REQUIRE_FALSE(FindSubresource(surface, cached, mip_address, RelaxedOptions::RequireBlockLayout,
                                  false, true));
}
