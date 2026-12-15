// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include "common/common_types.h"

namespace Vulkan::Nvn {

// Continue feeding the GPU during long replays. Space later pieces farther apart to
// amortize command buffer submission and avoid splitting short passes and storage shadows.
[[nodiscard]] constexpr bool CoalescedEarlySubmitDue(u32 pieces, u64 elapsed_us, u64 normal_us,
                                                      u64 pass_us, bool pass_open, bool shadows) {
    if (pieces >= 2) {
        normal_us = (std::max<u64>)(normal_us, 3500);
    }
    if (pass_open || shadows) {
        if (pass_us == 0) {
            return false;
        }
        normal_us = (std::max)(normal_us, pass_us);
    }
    return elapsed_us >= normal_us;
}

} // namespace Vulkan::Nvn
