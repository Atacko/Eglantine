/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include "dynarmic/common/math_util.h"

#include <array>

namespace Dynarmic::Common {

u8 RecipEstimate(u64 a) {
    using LUT = std::array<u8, 256>;
    static constexpr u64 lut_offset = 256;

    static const LUT lut = [] {
        LUT result{};
        for (u64 i = 0; i < result.size(); i++) {
            u64 a = i + lut_offset;

            a = a * 2 + 1;
            u64 b = (1u << 19) / a;
            result[i] = static_cast<u8>((b + 1) / 2);
        }
        return result;
    }();

    return lut[a - lut_offset];
}

u8 RecipSqrtEstimate(u64 a) {
    using LUT = std::array<u8, 512>;

    static const LUT lut = [] {
        LUT result{};
        for (u64 i = 128; i < result.size(); i++) {
            u64 a = i;

            if (a < 256) {
                a = a * 2 + 1;
            } else {
                a = (a | 1) * 2;
            }

            u64 b = 512;
            while (a * (b + 1) * (b + 1) < (1u << 28)) {
                b++;
            }

            result[i] = static_cast<u8>((b + 1) / 2);
        }
        return result;
    }();

    return lut[a & 0x1FF];
}

}
