// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include "dynarmic/mcl/bit.hpp"
#include "common/common_types.h"

namespace Dynarmic::FP {

class FPSR final {
public:
    FPSR() = default;
    FPSR(const FPSR&) = default;
    FPSR(FPSR&&) = default;
    explicit FPSR(u32 data)
            : value{data & mask} {}

    FPSR& operator=(const FPSR&) = default;
    FPSR& operator=(FPSR&&) = default;
    FPSR& operator=(u32 data) {
        value = data & mask;
        return *this;
    }

    bool N() const {
        return mcl::bit::get_bit<31>(value);
    }

    void N(bool N_) {
        value = mcl::bit::set_bit<31>(value, N_);
    }

    bool Z() const {
        return mcl::bit::get_bit<30>(value);
    }

    void Z(bool Z_) {
        value = mcl::bit::set_bit<30>(value, Z_);
    }

    bool C() const {
        return mcl::bit::get_bit<29>(value);
    }

    void C(bool C_) {
        value = mcl::bit::set_bit<29>(value, C_);
    }

    bool V() const {
        return mcl::bit::get_bit<28>(value);
    }

    void V(bool V_) {
        value = mcl::bit::set_bit<28>(value, V_);
    }

    bool QC() const {
        return mcl::bit::get_bit<27>(value);
    }

    void QC(bool QC_) {
        value = mcl::bit::set_bit<27>(value, QC_);
    }

    bool IDC() const {
        return mcl::bit::get_bit<7>(value);
    }

    void IDC(bool IDC_) {
        value = mcl::bit::set_bit<7>(value, IDC_);
    }

    bool IXC() const {
        return mcl::bit::get_bit<4>(value);
    }

    void IXC(bool IXC_) {
        value = mcl::bit::set_bit<4>(value, IXC_);
    }

    bool UFC() const {
        return mcl::bit::get_bit<3>(value);
    }

    void UFC(bool UFC_) {
        value = mcl::bit::set_bit<3>(value, UFC_);
    }

    bool OFC() const {
        return mcl::bit::get_bit<2>(value);
    }

    void OFC(bool OFC_) {
        value = mcl::bit::set_bit<2>(value, OFC_);
    }

    bool DZC() const {
        return mcl::bit::get_bit<1>(value);
    }

    void DZC(bool DZC_) {
        value = mcl::bit::set_bit<1>(value, DZC_);
    }

    bool IOC() const {
        return mcl::bit::get_bit<0>(value);
    }

    void IOC(bool IOC_) {
        value = mcl::bit::set_bit<0>(value, IOC_);
    }

    u32 Value() const {
        return value;
    }

private:
    static constexpr u32 mask = 0xF800009F;
    u32 value = 0;
};

inline bool operator==(FPSR lhs, FPSR rhs) {
    return lhs.Value() == rhs.Value();
}

inline bool operator!=(FPSR lhs, FPSR rhs) {
    return !operator==(lhs, rhs);
}

}
