// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>

#include "common/common_types.h"
#include "shader_recompiler/frontend/ir/value.h"

namespace Shader::Optimization {

constexpr u32 MaskCanBeMinusOne{1u << 0};
constexpr u32 MaskCanBeZero{1u << 1};
constexpr u32 MaskCanBeOne{1u << 2};
constexpr u32 MaskUnknown{0};

constexpr u32 MaxMaskAnalysisDepth{8};

// negation maps -1 -> 1, 0 -> 0 and 1 -> -1: swap the -1 and 1 bits, keep 0
inline u32 NegateMask(u32 values) {
    return (values & MaskCanBeZero) | ((values & MaskCanBeMinusOne) << 2) |
           ((values & MaskCanBeOne) >> 2);
}

// x + 1 with x != 1: -1 becomes 0, 0 becomes 1
inline u32 AddOneToMask(u32 values) {
    return values << 1;
}

// x - 1 with x != -1: 0 becomes -1, 1 becomes 0
inline u32 SubtractOneFromMask(u32 values) {
    return values >> 1;
}

/// Return the possible values in {-1, 0, 1}, or MaskUnknown if any operand
/// or result could leave that domain. Bound recursion through nested merges.
inline u32 MaskValues(const IR::Value& value, u32 depth = 0) {
    const IR::Value resolved{value.Resolve()};
    if (resolved.IsImmediate()) {
        if (resolved.Type() != IR::Type::U32) {
            return MaskUnknown;
        }
        switch (resolved.U32()) {
        case 0xffffffffU:
            return MaskCanBeMinusOne;
        case 0:
            return MaskCanBeZero;
        case 1:
            return MaskCanBeOne;
        default:
            return MaskUnknown;
        }
    }
    if (depth >= MaxMaskAnalysisDepth) {
        return MaskUnknown;
    }
    const IR::Inst* const inst{resolved.InstRecursive()};
    switch (inst->GetOpcode()) {
    case IR::Opcode::SelectU32: {
        const u32 true_values{MaskValues(inst->Arg(1), depth + 1)};
        const u32 false_values{MaskValues(inst->Arg(2), depth + 1)};
        return true_values != MaskUnknown && false_values != MaskUnknown
                   ? true_values | false_values
                   : MaskUnknown;
    }
    case IR::Opcode::INeg32:
        return NegateMask(MaskValues(inst->Arg(0), depth + 1));
    case IR::Opcode::IAdd32:
    case IR::Opcode::ISub32: {
        // Treat subtraction as addition of the negated right operand. Only
        // equal nonzero signs can escape the mask domain (to -2 or 2).
        const u32 lhs = MaskValues(inst->Arg(0), depth + 1);
        if (lhs == MaskUnknown) {
            return MaskUnknown;
        }
        u32 rhs = MaskValues(inst->Arg(1), depth + 1);
        if (inst->GetOpcode() == IR::Opcode::ISub32) {
            rhs = NegateMask(rhs);
        }
        if (rhs == MaskUnknown || (lhs & rhs & (MaskCanBeMinusOne | MaskCanBeOne)) != 0) {
            return MaskUnknown;
        }
        u32 values = (rhs & MaskCanBeZero) ? lhs : 0;
        if (rhs & MaskCanBeOne) {
            values |= AddOneToMask(lhs);
        }
        if (rhs & MaskCanBeMinusOne) {
            values |= SubtractOneFromMask(lhs);
        }
        return values;
    }
    case IR::Opcode::Phi: {
        u32 values{};
        for (size_t index = 0; index < inst->NumArgs(); ++index) {
            const u32 arg_values{MaskValues(inst->Arg(index), depth + 1)};
            if (arg_values == MaskUnknown) {
                return MaskUnknown;
            }
            values |= arg_values;
        }
        return values;
    }
    default:
        return MaskUnknown;
    }
}

} // namespace Shader::Optimization
