// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"

namespace Vulkan {

inline constexpr u64 UnbackedImageTexelThreshold = u64{1} << 28;

constexpr bool ShouldLeaveImageUnbacked(u64 texels, u64 required_bytes, u64 device_local_bytes) {
    if (texels <= UnbackedImageTexelThreshold) {
        return false;
    }
    return required_bytes == 0 || required_bytes > device_local_bytes / 4;
}

}
