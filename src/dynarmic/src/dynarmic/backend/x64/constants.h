// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <optional>

#include "dynarmic/mcl/bit.hpp"
#include "common/common_types.h"

#include "dynarmic/common/fp/rounding_mode.h"

namespace Dynarmic::Backend::X64 {

namespace Cmp {
constexpr u8 Equal_OQ = 0;
constexpr u8 LessThan_OS = 1;
constexpr u8 LessEqual_OS = 2;
constexpr u8 Unordered_Q = 3;
constexpr u8 NotEqual_UQ = 4;
constexpr u8 NotLessThan_US = 5;
constexpr u8 NotLessEqual_US = 6;
constexpr u8 Ordered_Q = 7;
constexpr u8 Equal_UQ = 8;
constexpr u8 NotGreaterEqual_US = 9;
constexpr u8 NotGreaterThan_US = 10;
constexpr u8 False_OQ = 11;
constexpr u8 NotEqual_OQ = 12;
constexpr u8 GreaterEqual_OS = 13;
constexpr u8 GreaterThan_OS = 14;
constexpr u8 True_UQ = 15;
constexpr u8 Equal_OS = 16;
constexpr u8 LessThan_OQ = 17;
constexpr u8 LessEqual_OQ = 18;
constexpr u8 Unordered_S = 19;
constexpr u8 NotEqual_US = 20;
constexpr u8 NotLessThan_UQ = 21;
constexpr u8 NotLessEqual_UQ = 22;
constexpr u8 Ordered_S = 23;
constexpr u8 Equal_US = 24;
constexpr u8 NotGreaterEqual_UQ = 25;
constexpr u8 NotGreaterThan_UQ = 26;
constexpr u8 False_OS = 27;
constexpr u8 NotEqual_OS = 28;
constexpr u8 GreaterEqual_OQ = 29;
constexpr u8 GreaterThan_OQ = 30;
constexpr u8 True_US = 31;
}

namespace CmpInt {
constexpr u8 Equal = 0x0;
constexpr u8 LessThan = 0x1;
constexpr u8 LessEqual = 0x2;
constexpr u8 False = 0x3;
constexpr u8 NotEqual = 0x4;
constexpr u8 NotLessThan = 0x5;
constexpr u8 GreaterEqual = 0x5;
constexpr u8 NotLessEqual = 0x6;
constexpr u8 GreaterThan = 0x6;
constexpr u8 True = 0x7;
}

namespace Tern {
constexpr u8 a = 0b11110000;
constexpr u8 b = 0b11001100;
constexpr u8 c = 0b10101010;
}

namespace FpClass {
constexpr u8 QNaN = 0b00000001;
constexpr u8 ZeroPos = 0b00000010;
constexpr u8 ZeroNeg = 0b00000100;
constexpr u8 InfPos = 0b00001000;
constexpr u8 InfNeg = 0b00010000;
constexpr u8 Denormal = 0b00100000;
constexpr u8 Negative = 0b01000000;
constexpr u8 SNaN = 0b10000000;
}

enum class FpFixup : u8 {
    Dest = 0b0000,
    Norm_Src = 0b0001,
    QNaN_Src = 0b0010,
    IndefNaN = 0b0011,
    NegInf = 0b0100,
    PosInf = 0b0101,
    Inf_Src = 0b0110,
    NegZero = 0b0111,
    PosZero = 0b1000,
    NegOne = 0b1001,
    PosOne = 0b1010,
    Half = 0b1011,
    Ninety = 0b1100,
    HalfPi = 0b1101,
    PosMax = 0b1110,
    NegMax = 0b1111,
};

constexpr u32 FixupLUT(FpFixup src_qnan = FpFixup::Dest,
                       FpFixup src_snan = FpFixup::Dest,
                       FpFixup src_zero = FpFixup::Dest,
                       FpFixup src_posone = FpFixup::Dest,
                       FpFixup src_neginf = FpFixup::Dest,
                       FpFixup src_posinf = FpFixup::Dest,
                       FpFixup src_neg = FpFixup::Dest,
                       FpFixup src_pos = FpFixup::Dest) {
    u32 fixup_lut = 0;
    fixup_lut = mcl::bit::set_bits<0, 3, u32>(fixup_lut, static_cast<u32>(src_qnan));
    fixup_lut = mcl::bit::set_bits<4, 7, u32>(fixup_lut, static_cast<u32>(src_snan));
    fixup_lut = mcl::bit::set_bits<8, 11, u32>(fixup_lut, static_cast<u32>(src_zero));
    fixup_lut = mcl::bit::set_bits<12, 15, u32>(fixup_lut, static_cast<u32>(src_posone));
    fixup_lut = mcl::bit::set_bits<16, 19, u32>(fixup_lut, static_cast<u32>(src_neginf));
    fixup_lut = mcl::bit::set_bits<20, 23, u32>(fixup_lut, static_cast<u32>(src_posinf));
    fixup_lut = mcl::bit::set_bits<24, 27, u32>(fixup_lut, static_cast<u32>(src_neg));
    fixup_lut = mcl::bit::set_bits<28, 31, u32>(fixup_lut, static_cast<u32>(src_pos));
    return fixup_lut;
}

enum class FpRangeSelect : u8 {
    Min = 0b00,
    Max = 0b01,
    AbsMin = 0b10,
    AbsMax = 0b11,
};

enum class FpRangeSign : u8 {
    A = 0b00,
    Preserve = 0b01,
    Positive = 0b10,
    Negative = 0b11,
};

constexpr u8 FpRangeLUT(FpRangeSelect range_select, FpRangeSign range_sign) {
    u8 range_lut = 0;
    range_lut = mcl::bit::set_bits<0, 1, u8>(range_lut, static_cast<u8>(range_select));
    range_lut = mcl::bit::set_bits<2, 3, u8>(range_lut, static_cast<u8>(range_sign));
    return range_lut;
}

constexpr std::optional<int> ConvertRoundingModeToX64Immediate(FP::RoundingMode rounding_mode) {
    switch (rounding_mode) {
    case FP::RoundingMode::ToNearest_TieEven:
        return 0b00;
    case FP::RoundingMode::TowardsPlusInfinity:
        return 0b10;
    case FP::RoundingMode::TowardsMinusInfinity:
        return 0b01;
    case FP::RoundingMode::TowardsZero:
        return 0b11;
    default:
        return std::nullopt;
    }
}

}
