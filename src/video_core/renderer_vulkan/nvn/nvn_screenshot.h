// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <cstddef>
#include <span>

#include "common/common_types.h"
#include "common/hdr.h"
#include "common/math_util.h"

namespace Vulkan::Nvn {

namespace Rescale {
struct Factor;
}

struct PixelRect {
    u32 x{};
    u32 y{};
    u32 width{};
    u32 height{};

    [[nodiscard]] constexpr bool operator==(const PixelRect&) const = default;
};

[[nodiscard]] PixelRect CropRectOf(s32 x, s32 y, s32 width, s32 height, u32 source_width,
                                   u32 source_height);

[[nodiscard]] PixelRect ScalePresentCrop(const PixelRect& guest_crop, const Rescale::Factor& scale,
                                        u32 source_width, u32 source_height);

[[nodiscard]] Common::Rectangle<f32> NormalizePresentCrop(const PixelRect& crop, u32 source_width,
                                                         u32 source_height);

[[nodiscard]] PixelRect FitPresentRect(u32 source_width, u32 source_height, u32 frame_width,
                                       u32 frame_height);

[[nodiscard]] PixelRect PresentRectOf(const Common::Rectangle<u32>& screen, u32 layout_width,
                                      u32 layout_height, u32 source_width, u32 source_height,
                                      u32 frame_width, u32 frame_height);

enum class FramePixelFormat : u8 {
    Bgra8,
    Rgba8,
    Rgba16F,
};

[[nodiscard]] constexpr size_t BytesPerPixel(FramePixelFormat format) {
    return format == FramePixelFormat::Rgba16F ? 8 : 4;
}

void ConvertFramePixel(const u8* source, FramePixelFormat format, Common::Hdr::Encoding encoding,
                       f32 paper_white_nits, u8* target);

struct Picture {
    u32 width{};
    u32 height{};
    FramePixelFormat format{FramePixelFormat::Bgra8};
    Common::Hdr::Encoding encoding{Common::Hdr::Encoding::Srgb};
    f32 paper_white_nits{static_cast<f32>(Common::Hdr::ReferencePaperWhiteNits)};
};

[[nodiscard]] PixelRect ScreenRect(const Common::Rectangle<u32>& screen, u32 width, u32 height);

[[nodiscard]] bool ConvertPicture(std::span<const u8> pixels, const Picture& picture, bool opaque,
                                  std::span<u8> destination);

}
