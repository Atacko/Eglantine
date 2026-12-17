// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <optional>

#include "common/assert.h"
#include "dynarmic/mcl/bit.hpp"
#include "common/common_types.h"

#include "dynarmic/common/fp/rounding_mode.h"

namespace Dynarmic::FP {

class FPCR final {
public:
    FPCR() = default;
    FPCR(const FPCR&) = default;
    FPCR(FPCR&&) = default;
    explicit FPCR(u32 data)
            : value{data & mask} {}

    FPCR& operator=(const FPCR&) = default;
    FPCR& operator=(FPCR&&) = default;
    FPCR& operator=(u32 data) {
        value = data & mask;
        return *this;
    }

    bool AHP() const {
        return mcl::bit::get_bit<26>(value);
    }

    void AHP(bool ahp) {
        value = mcl::bit::set_bit<26>(value, ahp);
    }

    bool DN() const {
        return mcl::bit::get_bit<25>(value);
    }

    void DN(bool dn) {
        value = mcl::bit::set_bit<25>(value, dn);
    }

    bool FZ() const {
        return mcl::bit::get_bit<24>(value);
    }

    void FZ(bool fz) {
        value = mcl::bit::set_bit<24>(value, fz);
    }

    FP::RoundingMode RMode() const {
        return static_cast<FP::RoundingMode>(mcl::bit::get_bits<22, 23>(value));
    }

    void RMode(FP::RoundingMode rounding_mode) {
        ASSERT(static_cast<u32>(rounding_mode) <= 0b11 && "FPCR: Invalid rounding mode");
        value = mcl::bit::set_bits<22, 23>(value, static_cast<u32>(rounding_mode));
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

    void Stride(size_t stride) {
        ASSERT(stride >= 1 && stride <= 2 && "FPCR: Invalid stride");
        value = mcl::bit::set_bits<20, 21>(value, stride == 1 ? 0b00u : 0b11u);
    }

    bool FZ16() const {
        return mcl::bit::get_bit<19>(value);
    }

    void FZ16(bool fz16) {
        value = mcl::bit::set_bit<19>(value, fz16);
    }

    size_t Len() const {
        return mcl::bit::get_bits<16, 18>(value) + 1;
    }

    void Len(size_t len) {
        ASSERT(len >= 1 && len <= 8 && "FPCR: Invalid len");
        value = mcl::bit::set_bits<16, 18>(value, static_cast<u32>(len - 1));
    }

    bool IDE() const {
        return mcl::bit::get_bit<15>(value);
    }

    void IDE(bool ide) {
        value = mcl::bit::set_bit<15>(value, ide);
    }

    bool IXE() const {
        return mcl::bit::get_bit<12>(value);
    }

    void IXE(bool ixe) {
        value = mcl::bit::set_bit<12>(value, ixe);
    }

    bool UFE() const {
        return mcl::bit::get_bit<11>(value);
    }

    void UFE(bool ufe) {
        value = mcl::bit::set_bit<11>(value, ufe);
    }

    bool OFE() const {
        return mcl::bit::get_bit<10>(value);
    }

    void OFE(bool ofe) {
        value = mcl::bit::set_bit<10>(value, ofe);
    }

    bool DZE() const {
        return mcl::bit::get_bit<9>(value);
    }

    void DZE(bool dze) {
        value = mcl::bit::set_bit<9>(value, dze);
    }

    bool IOE() const {
        return mcl::bit::get_bit<8>(value);
    }

    void IOE(bool ioe) {
        value = mcl::bit::set_bit<8>(value, ioe);
    }

    u32 Value() const {
        return value;
    }

    FPCR ASIMDStandardValue() const {
        FPCR stdvalue;
        stdvalue.AHP(AHP());
        stdvalue.FZ16(FZ16());
        stdvalue.FZ(true);
        stdvalue.DN(true);
        return stdvalue;
    }

private:
    static constexpr u32 mask = 0x07FF9F00;
    u32 value = 0;
};

inline bool operator==(FPCR lhs, FPCR rhs) {
    return lhs.Value() == rhs.Value();
}

inline bool operator!=(FPCR lhs, FPCR rhs) {
    return !operator==(lhs, rhs);
}

}
