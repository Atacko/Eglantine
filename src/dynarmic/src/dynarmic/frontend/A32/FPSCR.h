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

namespace Dynarmic::A32 {

class FPSCR final {
public:
    FPSCR() = default;
    FPSCR(const FPSCR&) = default;
    FPSCR(FPSCR&&) = default;
    explicit FPSCR(u32 data)
            : value{data & mask} {}

    FPSCR& operator=(const FPSCR&) = default;
    FPSCR& operator=(FPSCR&&) = default;
    FPSCR& operator=(u32 data) {
        value = data & mask;
        return *this;
    }

    bool N() const {
        return mcl::bit::get_bit<31>(value);
    }

    bool Z() const {
        return mcl::bit::get_bit<30>(value);
    }

    bool C() const {
        return mcl::bit::get_bit<29>(value);
    }

    bool V() const {
        return mcl::bit::get_bit<28>(value);
    }

    bool QC() const {
        return mcl::bit::get_bit<27>(value);
    }

    bool AHP() const {
        return mcl::bit::get_bit<26>(value);
    }

    bool DN() const {
        return mcl::bit::get_bit<25>(value);
    }

    bool FTZ() const {
        return mcl::bit::get_bit<24>(value);
    }

    FP::RoundingMode RMode() const {
        return static_cast<FP::RoundingMode>(mcl::bit::get_bits<22, 23>(value));
    }

    std::optional<size_t> Stride() const {
        switch (mcl::bit::get_bits<20, 21>(value)) {
        case 0b00:
            return 1;
        case 0b11:
            return 2;
        default:
            return std::nullopt;
        }
    }

    size_t Len() const {
        return mcl::bit::get_bits<16, 18>(value) + 1;
    }

    bool IDE() const {
        return mcl::bit::get_bit<15>(value);
    }

    bool IXE() const {
        return mcl::bit::get_bit<12>(value);
    }

    bool UFE() const {
        return mcl::bit::get_bit<11>(value);
    }

    bool OFE() const {
        return mcl::bit::get_bit<10>(value);
    }

    bool DZE() const {
        return mcl::bit::get_bit<9>(value);
    }

    bool IOE() const {
        return mcl::bit::get_bit<8>(value);
    }

    bool IDC() const {
        return mcl::bit::get_bit<7>(value);
    }

    bool IXC() const {
        return mcl::bit::get_bit<4>(value);
    }

    bool UFC() const {
        return mcl::bit::get_bit<3>(value);
    }

    bool OFC() const {
        return mcl::bit::get_bit<2>(value);
    }

    bool DZC() const {
        return mcl::bit::get_bit<1>(value);
    }

    bool IOC() const {
        return mcl::bit::get_bit<0>(value);
    }

    bool InRunFastMode() const {
        constexpr u32 runfast_mask = 0x03001F00;
        constexpr u32 expected = 0x03000000;

        return (value & runfast_mask) == expected;
    }

    u32 Value() const {
        return value;
    }

private:
    static constexpr u32 mask = 0xFFF79F9F;
    u32 value = 0;
};

inline bool operator==(FPSCR lhs, FPSCR rhs) {
    return lhs.Value() == rhs.Value();
}

inline bool operator!=(FPSCR lhs, FPSCR rhs) {
    return !operator==(lhs, rhs);
}

}
