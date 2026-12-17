// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include "common/common_types.h"
#include <cstddef>

namespace Dynarmic::Backend::X64::NZCV {

constexpr u32 arm_mask = 0xF000'0000;
constexpr u32 x64_mask = 0xC101;

constexpr std::size_t x64_n_flag_bit = 15;
constexpr std::size_t x64_z_flag_bit = 14;
constexpr std::size_t x64_c_flag_bit = 8;
constexpr std::size_t x64_v_flag_bit = 0;

constexpr u32 to_x64_multiplier = 0x1081;

constexpr u32 from_x64_multiplier = 0x1021'0000;

inline u32 ToX64(u32 nzcv) {
    return ((nzcv >> 28) * to_x64_multiplier) & x64_mask;
}

inline u32 FromX64(u32 x64_flags) {
    return ((x64_flags & x64_mask) * from_x64_multiplier) & arm_mask;
}

}
