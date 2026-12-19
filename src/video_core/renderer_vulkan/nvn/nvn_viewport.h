// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include "common/common_types.h"

namespace Vulkan::Nvn {

struct ViewportRect {
    float x;
    float y;
    float width;
    float height;
};

[[nodiscard]] constexpr ViewportRect ToVulkanViewport(ViewportRect rect, bool lower_left,
                                                      bool invert_y = false) {
    if (lower_left != invert_y) {
        return rect;
    }
    return {rect.x, rect.y + rect.height, rect.width, -rect.height};
}

[[nodiscard]] constexpr bool PresentFlipsY(u32 window_origin) {
    return window_origin == 0;
}

[[nodiscard]] constexpr bool VulkanFrontFaceCcw(bool nvn_ccw, bool invert = false) {
    return nvn_ccw != invert;
}

}
