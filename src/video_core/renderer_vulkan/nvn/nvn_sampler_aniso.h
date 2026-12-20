// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <bit>
#include <cmath>

#include "common/common_types.h"
#include "common/settings.h"
#include "video_core/nvn/sink.h"
#include "video_core/textures/texture.h"
#include "video_core/vulkan_common/vulkan.h"

namespace Vulkan::Nvn {

[[nodiscard]] constexpr s32 AnisotropyBoostSteps(Settings::AnisotropyMode mode,
                                                 u32 resolution_scale) noexcept {
    switch (mode) {
    case Settings::AnisotropyMode::Default:
    case Settings::AnisotropyMode::X2:
    case Settings::AnisotropyMode::X4:
    case Settings::AnisotropyMode::X8:
    case Settings::AnisotropyMode::X16:
        return s32(mode) - 1;
    case Settings::AnisotropyMode::Automatic:
        return resolution_scale > 1U ? static_cast<s32>(resolution_scale - 1U) : 0;
    }
    return 0;
}

[[nodiscard]] inline s32 CurrentAnisotropyBoostSteps() noexcept {
    const auto& info = Settings::values.resolution_info;
    const u32 resolution_scale = (info.up_scale >> info.down_shift) / info.down_divisor;
    return AnisotropyBoostSteps(Settings::values.max_anisotropy.GetValue(), resolution_scale);
}

[[nodiscard]] constexpr bool SamplerAcceptsAddedAnisotropy(bool mipmapped, bool full_lod_range,
                                                           bool min_linear,
                                                           bool weighted_average,
                                                           bool depth_compare) noexcept {
    return mipmapped && full_lod_range && min_linear && weighted_average && !depth_compare;
}

[[nodiscard]] inline f32 BoostedAnisotropy(f32 guest, bool accepts_added, s32 steps) noexcept {
    if (steps <= 0 || (guest < 2.0f && !accepts_added)) {
        return guest;
    }
    const f32 normalized = std::isfinite(guest) ? std::clamp(guest, 1.0f, 65536.0f) : 1.0f;
    const u32 base = std::bit_floor(static_cast<u32>(normalized));
    return std::ldexp(static_cast<f32>(base), steps);
}

[[nodiscard]] inline f32 SamplerAnisotropy(const VideoCommon::Nvn::SamplerDesc& d, s32 steps) {
    const bool accepts_added = SamplerAcceptsAddedAnisotropy(
        d.min_filter >= 2,
        d.lod_min < 1.0f / 256.0f && d.lod_max >= 1.0f,
        (d.min_filter & 1) != 0, d.reduction == 0, d.compare_mode == 1);
    return BoostedAnisotropy(d.max_anisotropy, accepts_added, steps);
}

[[nodiscard]] inline bool ViewSupportsAnisotropy(VkFormat format, VkImageViewType type,
                                                 u32 levels) {
    if (levels <= 1 ||
        (type != VK_IMAGE_VIEW_TYPE_2D && type != VK_IMAGE_VIEW_TYPE_2D_ARRAY)) {
        return false;
    }
    switch (format) {
    case VK_FORMAT_R8_UNORM:
    case VK_FORMAT_R8_SNORM:
    case VK_FORMAT_R8_SINT:
    case VK_FORMAT_R8_UINT:
    case VK_FORMAT_BC4_UNORM_BLOCK:
    case VK_FORMAT_BC4_SNORM_BLOCK:
    case VK_FORMAT_BC5_UNORM_BLOCK:
    case VK_FORMAT_BC5_SNORM_BLOCK:
    case VK_FORMAT_R32G32_SFLOAT:
    case VK_FORMAT_R32G32_SINT:
    case VK_FORMAT_R32_SFLOAT:
    case VK_FORMAT_R16_SFLOAT:
    case VK_FORMAT_R16_UNORM:
    case VK_FORMAT_R16_SNORM:
    case VK_FORMAT_R16_UINT:
    case VK_FORMAT_R16_SINT:
    case VK_FORMAT_R16G16_UNORM:
    case VK_FORMAT_R16G16_SFLOAT:
    case VK_FORMAT_R16G16_UINT:
    case VK_FORMAT_R16G16_SINT:
    case VK_FORMAT_R16G16_SNORM:
    case VK_FORMAT_R8G8_UNORM:
    case VK_FORMAT_R8G8_SNORM:
    case VK_FORMAT_R8G8_SINT:
    case VK_FORMAT_R8G8_UINT:
    case VK_FORMAT_R32G32_UINT:
    case VK_FORMAT_R32_UINT:
    case VK_FORMAT_R32_SINT:
    case VK_FORMAT_R4G4_UNORM_PACK8:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return false;
    default:
        return true;
    }
}

struct SamplerAnisotropyFields {
    VkBool32 enable;
    f32 max_anisotropy;
};

[[nodiscard]] inline SamplerAnisotropyFields SamplerAnisotropyOf(
    const VideoCommon::Nvn::SamplerDesc& d, s32 steps, f32 max_limit) {
    const f32 value = steps > 0 ? SamplerAnisotropy(d, steps) : d.max_anisotropy;
    return {static_cast<VkBool32>(value > 1.0f),
            std::clamp(value, 1.0f, steps > 0 ? max_limit : 16.0f)};
}

[[nodiscard]] inline s32 SamplerStepsKey(const VideoCommon::Nvn::SamplerDesc& d, s32 steps,
                                         f32 max_limit) {
    if (steps > 0 && std::clamp(SamplerAnisotropy(d, steps), 1.0f, max_limit) !=
                         std::clamp(d.max_anisotropy, 1.0f, max_limit)) {
        return steps;
    }
    return 0;
}

}
