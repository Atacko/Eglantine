// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "common/settings.h"
#include "video_core/renderer_vulkan/nvn/nvn_features.h"

namespace Vulkan::Nvn {

struct PresentSettingsView {
    Settings::ScalingFilter scaling_filter{Settings::ScalingFilter::NearestNeighbor};
    Settings::AntiAliasing anti_aliasing{Settings::AntiAliasing::None};
    bool post_shader_active{};
    bool frame_gen{};
    Settings::FrameGenType frame_gen_type{Settings::FrameGenType::Fsr3};
};

[[nodiscard]] constexpr bool AreaHasAlignedKernel(u32 source_width, u32 source_height,
                                                  u32 target_width, u32 target_height) {
    const auto axis = [](u32 source, u32 target) {
        return target != 0 && (source == target || source == 2 * u64{target} ||
                               source == 4 * u64{target});
    };
    return axis(source_width, target_width) && axis(source_height, target_height);
}

[[nodiscard]] constexpr Settings::ScalingFilter WindowFilterFor(
    Settings::ScalingFilter filter, u32 source_width, u32 source_height, u32 target_width,
    u32 target_height) {
    using Settings::ScalingFilter;
    if (filter == ScalingFilter::ScaleForce && target_width != 0 && target_height != 0 &&
        source_width >= target_width && source_height >= target_height &&
        (source_width > target_width || source_height > target_height) &&
        ((source_width - target_width <= target_width &&
          source_height - target_height <= target_height) ||
         AreaHasAlignedKernel(source_width, source_height, target_width, target_height))) {
        return ScalingFilter::Area;
    }
    return filter;
}

[[nodiscard]] constexpr bool AreaBlitMatches(u32 source_width, u32 source_height, u32 target_width,
                                             u32 target_height) {
    const auto axis = [](u32 source, u32 target) {
        return target != 0 && (source == target || (source % 2 == 0 && source / 2 == target));
    };
    return axis(source_width, target_width) && axis(source_height, target_height);
}

[[nodiscard]] constexpr bool PresentNeedsPasses(const PresentSettingsView& view) {
    using Settings::ScalingFilter;
    return (view.scaling_filter != ScalingFilter::NearestNeighbor &&
            view.scaling_filter != ScalingFilter::Bilinear) ||
           view.anti_aliasing != Settings::AntiAliasing::None || view.post_shader_active;
}

[[nodiscard]] inline std::vector<std::string> SettingsNotApplied(const PresentSettingsView& view) {
    std::vector<std::string> result;
    if (view.anti_aliasing != Settings::AntiAliasing::None || view.post_shader_active) {
        result.emplace_back("Anti-aliasing or post-processing "
                            "(not available on VTX-HLE)");
    }
    if (view.frame_gen && !FrameGenTypeSupported(view.frame_gen_type)) {
        result.emplace_back("Frame Generation (not available on VTX-HLE)");
    }
    return result;
}

[[nodiscard]] inline PresentSettingsView CurrentPresentSettings() {
    PresentSettingsView view;
    view.scaling_filter = Settings::values.scaling_filter.GetValue();
    view.anti_aliasing = Settings::values.anti_aliasing.GetValue();
    view.post_shader_active = Settings::values.post_shader_enabled.GetValue() &&
                              !Settings::values.post_shader_chain.GetValue().empty();
    view.frame_gen = Settings::values.frame_gen.GetValue();
    view.frame_gen_type = Settings::values.frame_gen_type.GetValue();
    return view;
}

}
