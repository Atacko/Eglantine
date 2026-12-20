// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>

#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"

namespace Shader::Backend::SPIRV {
namespace {
bool UndefIsZero() {
    static const bool zero = [] {
        const char* const value = std::getenv("EDEN_NX2_UNDEF_ZERO");
        return value == nullptr || value[0] != '0';
    }();
    return zero;
}
}

Id EmitUndefU1(EmitContext& ctx) {
    return UndefIsZero() ? ctx.false_value : ctx.OpUndef(ctx.U1);
}

Id EmitUndefU8(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitUndefU16(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitUndefU32(EmitContext& ctx) {
    return UndefIsZero() ? ctx.u32_zero_value : ctx.OpUndef(ctx.U32[1]);
}

Id EmitUndefU64(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

}
