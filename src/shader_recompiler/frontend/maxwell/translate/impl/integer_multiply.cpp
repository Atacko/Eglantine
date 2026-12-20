// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "common/bit_field.h"
#include "shader_recompiler/frontend/maxwell/translate/impl/impl.h"

namespace Shader::Maxwell {
namespace {

IR::U32 Multiply(IR::IREmitter& ir, const IR::U32& a, const IR::U32& b, bool high,
                 bool signed_a, bool signed_b) {
    if (!high) {
        return ir.IMul(a, b);
    }
    const auto mask = ir.Imm32(0xffffU);
    const auto shift = ir.Imm32(16U);
    const auto a_lo = ir.BitwiseAnd(a, mask);
    const auto b_lo = ir.BitwiseAnd(b, mask);
    const auto a_hi = ir.ShiftRightLogical(a, shift);
    const auto b_hi = ir.ShiftRightLogical(b, shift);

    const auto low = ir.IMul(a_lo, b_lo);
    const auto middle_a = ir.IAdd(ir.IMul(a_hi, b_lo), ir.ShiftRightLogical(low, shift));
    const auto middle_b = ir.IAdd(ir.IMul(a_lo, b_hi), ir.BitwiseAnd(middle_a, mask));
    IR::U32 upper = ir.IAdd(ir.IMul(a_hi, b_hi), ir.ShiftRightLogical(middle_a, shift));
    upper = ir.IAdd(upper, ir.ShiftRightLogical(middle_b, shift));
    if (signed_a) {
        upper = ir.ISub(upper, ir.BitwiseAnd(b, ir.ShiftRightArithmetic(a, ir.Imm32(31U))));
    }
    if (signed_b) {
        upper = ir.ISub(upper, ir.BitwiseAnd(a, ir.ShiftRightArithmetic(b, ir.Imm32(31U))));
    }
    return upper;
}

void IMUL(TranslatorVisitor& v, u64 insn, const IR::U32& b, bool immediate32) {
    union {
        u64 raw;
        BitField<0, 8, IR::Reg> dest;
        BitField<39, 1, u64> high;
        BitField<40, 1, u64> signed_a;
        BitField<41, 1, u64> signed_b;
        BitField<47, 1, u64> cc;
        BitField<52, 1, u64> imm_cc;
        BitField<53, 1, u64> imm_high;
        BitField<54, 1, u64> imm_signed_a;
        BitField<55, 1, u64> imm_signed_b;
    } const op{insn};
    if (immediate32 ? op.imm_cc != 0 : op.cc != 0) {
        throw NotImplementedException("IMUL CC");
    }
    const auto a = v.GetReg8(insn);
    v.X(op.dest, Multiply(v.ir, a, b, immediate32 ? op.imm_high != 0 : op.high != 0,
                          immediate32 ? op.imm_signed_a != 0 : op.signed_a != 0,
                          immediate32 ? op.imm_signed_b != 0 : op.signed_b != 0));
}

void IMAD(TranslatorVisitor& v, u64 insn, const IR::U32& b, const IR::U32& c) {
    union {
        u64 raw;
        BitField<0, 8, IR::Reg> dest;
        BitField<47, 1, u64> cc;
        BitField<48, 1, u64> signed_a;
        BitField<49, 1, u64> extended;
        BitField<50, 1, u64> sat;
        BitField<53, 1, u64> signed_b;
        BitField<54, 1, u64> high;
    } const op{insn};
    if (op.cc || op.extended || op.sat) {
        throw NotImplementedException("IMAD CC, X or SAT");
    }
    const auto product = Multiply(v.ir, v.GetReg8(insn), b, op.high != 0,
                                  op.signed_a != 0, op.signed_b != 0);
    v.X(op.dest, v.ir.IAdd(product, c));
}

}

void TranslatorVisitor::IMUL_reg(u64 insn) {
    IMUL(*this, insn, GetReg20(insn), false);
}

void TranslatorVisitor::IMUL_cbuf(u64 insn) {
    IMUL(*this, insn, GetCbuf(insn), false);
}

void TranslatorVisitor::IMUL_imm(u64 insn) {
    IMUL(*this, insn, GetImm20(insn), false);
}

void TranslatorVisitor::IMUL32I(u64 insn) {
    IMUL(*this, insn, GetImm32(insn), true);
}

void TranslatorVisitor::IMAD_reg(u64 insn) {
    IMAD(*this, insn, GetReg20(insn), GetReg39(insn));
}

void TranslatorVisitor::IMAD_rc(u64 insn) {
    IMAD(*this, insn, GetReg39(insn), GetCbuf(insn));
}

void TranslatorVisitor::IMAD_cr(u64 insn) {
    IMAD(*this, insn, GetCbuf(insn), GetReg39(insn));
}

void TranslatorVisitor::IMAD_imm(u64 insn) {
    IMAD(*this, insn, GetImm20(insn), GetReg39(insn));
}

}
