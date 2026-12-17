// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "shader_recompiler/backend/spirv/emit_spirv_instructions.h"
#include "shader_recompiler/backend/spirv/spirv_emit_context.h"
#include "shader_recompiler/frontend/ir/modifiers.h"

namespace Shader::Backend::SPIRV {
namespace {
Id Image(EmitContext& ctx, IR::TextureInstInfo info) {
    if (info.type == TextureType::Buffer) {
        const ImageBufferDefinition def{ctx.image_buffers.at(info.descriptor_index)};
        return def.id;
    } else {
        const ImageDefinition def{ctx.images.at(info.descriptor_index)};
        return def.id;
    }
}

std::pair<Id, Id> AtomicArgs(EmitContext& ctx) {
    const Id scope{ctx.Const(static_cast<u32>(spv::Scope::Device))};
    const Id semantics{ctx.u32_zero_value};
    return {scope, semantics};
}

Id ImageAtomicU32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords, Id value,
                  Id (Sirit::Module::*atomic_func)(Id, Id, Id, Id, Id)) {
    if (!index.IsImmediate() || index.U32() != 0) {
        throw NotImplementedException("Image indexing");
    }
    const auto info{inst->Flags<IR::TextureInstInfo>()};
    const Id image{Image(ctx, info)};
    const Id pointer{ctx.OpImageTexelPointer(ctx.image_u32, image, coords, ctx.Const(0U))};
    const auto [scope, semantics]{AtomicArgs(ctx)};
    return (ctx.*atomic_func)(ctx.U32[1], pointer, scope, semantics, value);
}
}

Id EmitImageAtomicIAdd32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicIAdd);
}

Id EmitImageAtomicSMin32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicSMin);
}

Id EmitImageAtomicUMin32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicUMin);
}

Id EmitImageAtomicSMax32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicSMax);
}

Id EmitImageAtomicUMax32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                         Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicUMax);
}

Id EmitImageAtomicInc32(EmitContext&, IR::Inst*, const IR::Value&, Id, Id) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitImageAtomicDec32(EmitContext&, IR::Inst*, const IR::Value&, Id, Id) {
    throw NotImplementedException("SPIR-V Instruction");
}

Id EmitImageAtomicAnd32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                        Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicAnd);
}

Id EmitImageAtomicOr32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                       Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicOr);
}

Id EmitImageAtomicXor32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                        Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicXor);
}

Id EmitImageAtomicExchange32(EmitContext& ctx, IR::Inst* inst, const IR::Value& index, Id coords,
                             Id value) {
    return ImageAtomicU32(ctx, inst, index, coords, value, &Sirit::Module::OpAtomicExchange);
}

Id EmitBindlessImageAtomicIAdd32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicSMin32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicUMin32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicSMax32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicUMax32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicInc32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicDec32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicAnd32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicOr32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicXor32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBindlessImageAtomicExchange32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicIAdd32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicSMin32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicUMin32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicSMax32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicUMax32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicInc32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicDec32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicAnd32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicOr32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicXor32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

Id EmitBoundImageAtomicExchange32(EmitContext& ctx) {
    return ctx.RejectUnsupportedInstruction();
}

}
