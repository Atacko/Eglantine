// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "common/common_types.h"
#include "common/game_ids.h"

namespace VideoCommon {

enum class NativeTensorLowering : u8 {
    None,
    Full,
    Compact,
};

[[nodiscard]] constexpr bool LowersNativeTensorPrograms(u64 program_id) noexcept {
    return program_id == Common::GameIds::DonkeyKongBananzaProgramId ||
           program_id == Common::GameIds::OcarinaOfTimeProgramId ||
           program_id == Common::GameIds::YoshiProgramId;
}

[[nodiscard]] constexpr bool UsesCompactNativeTensorPrograms(u64 program_id) noexcept {
    return program_id == Common::GameIds::OcarinaOfTimeProgramId;
}

[[nodiscard]] constexpr NativeTensorLowering NativeTensorLoweringFor(
    u64 program_id, bool guest_warp_compute) noexcept {
    if (!LowersNativeTensorPrograms(program_id)) {
        return NativeTensorLowering::None;
    }
    return UsesCompactNativeTensorPrograms(program_id) && guest_warp_compute
               ? NativeTensorLowering::Compact
               : NativeTensorLowering::Full;
}

}
