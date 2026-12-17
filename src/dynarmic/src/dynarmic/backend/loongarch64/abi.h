// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <initializer_list>

#include "dynarmic/backend/loongarch64/lagoon_cpp.h"

#include "common/common_types.h"

namespace Dynarmic::Backend::LoongArch64 {

constexpr la_gpr_t Xstate    = LA_S0;
constexpr la_gpr_t Xhalt     = LA_S1;
constexpr la_gpr_t Xscratch0 = LA_T7;
constexpr la_gpr_t Xscratch1 = LA_T8;

constexpr std::initializer_list<u32> GPR_ORDER{
    25, 26, 27, 28, 29, 30, 31,
    12, 13, 14, 15, 16, 17, 18,
    4,  5,  6,  7,  8,  9, 10, 11
};

constexpr std::initializer_list<u32> FPR_ORDER{
    24, 25, 26, 27, 28, 29, 30, 31,
    8,  9, 10, 11, 12, 13, 14, 15,
    16, 17, 18, 19, 20, 21, 22, 23,
    0,  1,  2,  3,  4,  5,  6,  7
};

}
