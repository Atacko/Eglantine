// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>

#include "common/common_types.h"

namespace Vulkan {

struct FramebufferSize {
    u32 width;
    u32 height;
    u32 layers;
};

constexpr FramebufferSize ClampFramebufferSize(FramebufferSize size, FramebufferSize max) {
    return {
        (std::max)(1U, (std::min)(size.width, max.width)),
        (std::max)(1U, (std::min)(size.height, max.height)),
        (std::max)(1U, (std::min)(size.layers, max.layers)),
    };
}

}
