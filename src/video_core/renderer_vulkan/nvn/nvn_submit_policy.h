// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include "common/common_types.h"

namespace Vulkan::Nvn {

[[nodiscard]] constexpr bool SubmitAtEventWait(u64 entries, u64 submitted, u64 completed) {
    return entries >= 4 && (submitted <= completed || submitted - completed <= 3);
}

[[nodiscard]] constexpr bool ReadyBatchDue(u64 age_us, u64 submitted, u64 completed,
                                             u64 first_us, u64 interval_us) {
    return age_us >= (submitted <= completed ? first_us : interval_us);
}

[[nodiscard]] constexpr u64 BusySubmitDelayUs(bool mario_kart_world, u64 backlog) {
    if (!mario_kart_world) {
        return 4000;
    }
    return backlog <= 3 ? 2000 : 8000;
}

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

}
