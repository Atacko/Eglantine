// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <bit>

#include "shader_recompiler/exception.h"
#include "shader_recompiler/frontend/ampere/translate/impl/impl.h"
#include "shader_recompiler/frontend/ir/modifiers.h"

namespace Shader::Ampere {
namespace {

u32 TexelBytes(TexturePixelFormat format) {
    switch (format) {
    case TexturePixelFormat::R8_UNORM:
    case TexturePixelFormat::R8_SNORM:
    case TexturePixelFormat::R8_SINT:
    case TexturePixelFormat::R8_UINT:
        return 1;
    case TexturePixelFormat::R16_FLOAT:
    case TexturePixelFormat::R16_UNORM:
    case TexturePixelFormat::R16_SNORM:
    case TexturePixelFormat::R16_UINT:
    case TexturePixelFormat::R16_SINT:
    case TexturePixelFormat::R8G8_UNORM:
    case TexturePixelFormat::R8G8_SNORM:
    case TexturePixelFormat::R8G8_SINT:
    case TexturePixelFormat::R8G8_UINT:
        return 2;
    case TexturePixelFormat::A8B8G8R8_UNORM:
    case TexturePixelFormat::A8B8G8R8_SNORM:
    case TexturePixelFormat::A8B8G8R8_SINT:
    case TexturePixelFormat::A8B8G8R8_UINT:
    case TexturePixelFormat::A2B10G10R10_UNORM:
    case TexturePixelFormat::A2B10G10R10_UINT:
    case TexturePixelFormat::B10G11R11_FLOAT:
    case TexturePixelFormat::R32_FLOAT:
    case TexturePixelFormat::R32_UINT:
    case TexturePixelFormat::R32_SINT:
    case TexturePixelFormat::R16G16_UNORM:
    case TexturePixelFormat::R16G16_FLOAT:
    case TexturePixelFormat::R16G16_UINT:
    case TexturePixelFormat::R16G16_SINT:
    case TexturePixelFormat::R16G16_SNORM:
        return 4;
    case TexturePixelFormat::R16G16B16A16_FLOAT:
    case TexturePixelFormat::R16G16B16A16_UNORM:
    case TexturePixelFormat::R16G16B16A16_SNORM:
    case TexturePixelFormat::R16G16B16A16_SINT:
    case TexturePixelFormat::R16G16B16A16_UINT:
    case TexturePixelFormat::R32G32_FLOAT:
    case TexturePixelFormat::R32G32_SINT:
    case TexturePixelFormat::R32G32_UINT:
        return 8;
    case TexturePixelFormat::R32G32B32A32_UINT:
    case TexturePixelFormat::R32G32B32A32_FLOAT:
    case TexturePixelFormat::R32G32B32A32_SINT:
        return 16;
    default:
        return 0;
    }
}

enum class ShuffleMode : u32 {
    IDX = 0,
    UP = 1,
    DOWN = 2,
    BFLY = 3,
};

[[nodiscard]] Shader::TextureType SurfaceDimensionToType(u32 dim) {
    switch (dim) {
    case 0U:
        return Shader::TextureType::Color1D;
    case 1U:
        return Shader::TextureType::Buffer;
    case 2U:
        return Shader::TextureType::ColorArray1D;
    case 3U:
        return Shader::TextureType::Color2D;
    case 4U:
        return Shader::TextureType::ColorArray2D;
    case 5U:
        return Shader::TextureType::Color3D;
    default:
        throw NotImplementedException("Invalid Ampere surface dimension {}", dim);
    }
}

[[nodiscard]] IR::Value MakeSurfaceCoords(TranslatorVisitor& v, u32 reg, u32 dim) {
    const auto array = [&](u32 idx) -> IR::U32 {
        return v.ir.BitFieldExtract(v.R(reg == 255U ? 255U : reg + idx), v.ir.Imm32(0U),
                                    v.ir.Imm32(16U));
    };
    const auto r = [&](u32 idx) -> IR::U32 {
        return v.R(reg == 255U ? 255U : reg + idx);
    };
    switch (dim) {
    case 0U:
    case 1U:
        return r(0U);
    case 2U:
        return v.ir.CompositeConstruct(r(0U), array(1U));
    case 3U:
        return v.ir.CompositeConstruct(r(0U), r(1U));
    case 4U:
        return v.ir.CompositeConstruct(r(0U), r(1U), array(2U));
    case 5U:
        return v.ir.CompositeConstruct(r(0U), r(1U), r(2U));
    default:
        throw NotImplementedException("Invalid Ampere surface dimension {}", dim);
    }
}

[[nodiscard]] IR::U32 RunShuffleOp(IR::IREmitter& ir, const IR::U32& value, const IR::U32& index,
                                   const IR::U32& mask, ShuffleMode mode) {
    const IR::U32 clamp = ir.BitFieldExtract(mask, ir.Imm32(0U), ir.Imm32(5U));
    const IR::U32 seg_mask = ir.BitFieldExtract(mask, ir.Imm32(8U), ir.Imm32(5U));
    switch (mode) {
    case ShuffleMode::IDX:
        return ir.ShuffleIndex(value, index, clamp, seg_mask);
    case ShuffleMode::UP:
        return ir.ShuffleUp(value, index, clamp, seg_mask);
    case ShuffleMode::DOWN:
        return ir.ShuffleDown(value, index, clamp, seg_mask);
    case ShuffleMode::BFLY:
        return ir.ShuffleButterfly(value, index, clamp, seg_mask);
    default:
        throw NotImplementedException("Invalid Ampere SHFL mode {}", static_cast<u32>(mode));
    }
}

} // Anonymous namespace

void TranslatorVisitor::SULD(const Instruction& insn) {
    const u32 channels = insn.Bits(72, 4);
    const u32 dimension = insn.Bits(61, 3);
    const IR::Value coords = MakeSurfaceCoords(*this, insn.Bits(24, 8), dimension);
    const IR::Value handle = TextureDescriptorHandle(insn.Bits(54, 5), insn.Bits(40, 14));

    IR::TextureInstInfo info{};
    info.type.Assign(SurfaceDimensionToType(dimension));
    info.image_format.Assign(ImageFormat::Typeless);
    const u32 order = insn.Bits(77, 4);
    const bool strong = order == 5U || order == 7U || order == 10U;
    if (strong) {
        ir.DeviceMemoryBarrier();
    }
    const IR::Value result = ir.ImageRead(handle, coords, info);
    if (strong) {
        ir.DeviceMemoryBarrier();
    }

    u32 dest = insn.Bits(16, 8);
    for (u32 component = 0U; component < 4U; ++component) {
        if (((channels >> component) & 1U) == 0U) {
            continue;
        }
        R(dest++, IR::U32{ir.CompositeExtract(result, component)});
    }
}

void TranslatorVisitor::SUST(const Instruction& insn) {
    const u32 channels = insn.Bits(72, 4);
    const u32 dimension = insn.Bits(61, 3);
    const u32 data = insn.Bits(32, 8);
    const bool strong = (insn.words[2] & ~0xfffU) == 0x0010a000U;

    const IR::Value coords = MakeSurfaceCoords(*this, insn.Bits(24, 8), dimension);
    const IR::Value handle =
        insn.Bits(0, 12) == 0x99cU
            ? IR::Value{R(insn.Bits(64, 8))}
            : TextureDescriptorHandle(insn.Bits(54, 5), insn.Bits(40, 14));

    IR::TextureInstInfo info{};
    info.type.Assign(SurfaceDimensionToType(dimension));
    info.image_format.Assign(ImageFormat::Typeless);

    if (strong) {
        ir.DeviceMemoryBarrier();
    }
    const auto data_at = [&](u32 idx) -> IR::U32 {
        return data == 255U ? ir.Imm32(0U) : R(data + idx);
    };
    IR::Value color;
    if (channels == 0xfU) {
        color = ir.CompositeConstruct(data_at(0U), data_at(1U), data_at(2U), data_at(3U));
    } else {
        const IR::Value texel = ir.ImageRead(handle, coords, info);
        std::array<IR::U32, 4> components;
        u32 src_idx = 0U;
        for (u32 component = 0U; component < 4U; ++component) {
            components[component] =
                ((channels >> component) & 1U) != 0U
                    ? data_at(src_idx++)
                    : IR::U32{ir.CompositeExtract(texel, component)};
        }
        color = ir.CompositeConstruct(components[0], components[1], components[2], components[3]);
    }
    ir.ImageWrite(handle, coords, color, info);
    if (strong) {
        ir.DeviceMemoryBarrier();
    }
}

void TranslatorVisitor::SUST_D(const Instruction& insn) {
    const u32 size = insn.Bits(73, 3), dimension = insn.Bits(61, 3);
    const u32 data = insn.Bits(32, 8), coord = insn.Bits(24, 8);
    const u32 binding = insn.Bits(54, 5), offset = insn.Bits(40, 14);
    const bool byte_address = insn.Bits(72, 1) != 0;
    const bool strong = (insn.words[2] & ~0xf00U) == 0x0010a000U;
    const IR::Value handle = TextureDescriptorHandle(binding, offset);
    const u32 store_bytes = size < 2U ? 1U : size < 4U ? 2U : 4U << (size - 4U);
    u32 texel_bytes = store_bytes;
    if (byte_address) {
        const u32 raw = env.ReadCbufValue(binding, offset * 4U);
        texel_bytes = TexelBytes(env.ReadTexturePixelFormat(raw));
        if (!texel_bytes || texel_bytes > store_bytes || store_bytes % texel_bytes) {
            throw NotImplementedException("Unsupported byte-addressed surface store");
        }
    }
    IR::TextureInstInfo info{};
    info.type.Assign(SurfaceDimensionToType(dimension));
    if (strong)
        ir.DeviceMemoryBarrier();
    for (u32 i = 0; i < store_bytes / texel_bytes; ++i) {
        IR::Value coords = MakeSurfaceCoords(*this, coord, dimension);
        if (byte_address) {
            const IR::U32 x =
                ir.IAdd(ir.ShiftRightLogical(R(coord), ir.Imm32(std::countr_zero(texel_bytes))),
                        ir.Imm32(i));
            if (dimension == 1U)
                coords = x;
            else if (dimension == 3U)
                coords = ir.CompositeConstruct(x, R(coord + 1U));
            else if (dimension == 4U)
                coords = ir.CompositeConstruct(
                    x, R(coord + 1U),
                    ir.BitFieldExtract(R(coord + 2U), ir.Imm32(0U), ir.Imm32(16U)));
            else
                coords = ir.CompositeConstruct(x, R(coord + 1U), R(coord + 2U));
        }
        info.image_format.Assign(
            texel_bytes == 1U
                ? (size == 1U && !byte_address ? ImageFormat::R8_SINT : ImageFormat::R8_UINT)
            : texel_bytes == 2U
                ? (size == 3U && !byte_address ? ImageFormat::R16_SINT : ImageFormat::R16_UINT)
            : texel_bytes == 4U ? ImageFormat::R32_UINT
            : texel_bytes == 8U ? ImageFormat::R32G32_UINT
                                : ImageFormat::R32G32B32A32_UINT);
        std::array<IR::U32, 4> values{ir.Imm32(0U), ir.Imm32(0U), ir.Imm32(0U), ir.Imm32(0U)};
        if (texel_bytes < 4U) {
            const u32 per_reg = 4U / texel_bytes;
            values[0] = ir.BitFieldExtract(
                R(data + i / per_reg), ir.Imm32((i % per_reg) * texel_bytes * 8U),
                ir.Imm32(texel_bytes * 8U), !byte_address && (size == 1U || size == 3U));
        } else {
            for (u32 j = 0; j < texel_bytes / 4U; ++j)
                values[j] = R(data + i * (texel_bytes / 4U) + j);
        }
        ir.ImageWrite(handle, coords,
                      ir.CompositeConstruct(values[0], values[1], values[2], values[3]), info);
    }
    if (strong)
        ir.DeviceMemoryBarrier();
}

void TranslatorVisitor::SUATOM(const Instruction& insn) {
    const u32 dimension = insn.Bits(61, 3);
    const u32 operation = insn.Bits(87, 4);
    const IR::Value coords = MakeSurfaceCoords(*this, insn.Bits(24, 8), dimension);
    const IR::Value handle =
        insn.Bits(0, 12) == 0x394U
            ? IR::Value{R(insn.Bits(64, 8))}
            : TextureDescriptorHandle(insn.Bits(54, 5), insn.Bits(40, 14));

    IR::TextureInstInfo info{};
    info.type.Assign(SurfaceDimensionToType(dimension));
    info.image_format.Assign(ImageFormat::R32_UINT);

    const IR::U32 operand = R(insn.Bits(32, 8));
    IR::Value result;
    if (operation == 0U) {
        result = ir.ImageAtomicIAdd(handle, coords, operand, info);
    } else if (operation == 6U) {
        result = ir.ImageAtomicOr(handle, coords, operand, info);
    } else if (operation == 8U) {
        result = ir.ImageAtomicExchange(handle, coords, operand, info);
    } else {
        throw NotImplementedException("Invalid Ampere SUATOM operation {}", operation);
    }
    R(insn.Bits(16, 8), IR::U32{result});
}

void TranslatorVisitor::SURED(const Instruction& insn) {
    const u32 dimension = insn.Bits(61, 3);
    const bool is_signed = insn.Bits(73, 3) == 1U;
    const u32 operation = insn.Bits(87, 4);
    const IR::Value coords = MakeSurfaceCoords(*this, insn.Bits(24, 8), dimension);
    const IR::Value handle = TextureDescriptorHandle(insn.Bits(54, 5), insn.Bits(40, 14));

    IR::TextureInstInfo info{};
    info.type.Assign(SurfaceDimensionToType(dimension));
    info.image_format.Assign(ImageFormat::R32_UINT);

    const IR::U32 operand = R(insn.Bits(32, 8));
    switch (operation) {
    case 0U:
        (void)ir.ImageAtomicIAdd(handle, coords, operand, info);
        break;
    case 1U:
        (void)ir.ImageAtomicIMin(handle, coords, operand, is_signed, info);
        break;
    case 2U:
        (void)ir.ImageAtomicIMax(handle, coords, operand, is_signed, info);
        break;
    case 5U:
        (void)ir.ImageAtomicAnd(handle, coords, operand, info);
        break;
    case 6U:
        (void)ir.ImageAtomicOr(handle, coords, operand, info);
        break;
    case 7U:
        (void)ir.ImageAtomicXor(handle, coords, operand, info);
        break;
    default:
        throw NotImplementedException("Invalid Ampere SURED operation {}", operation);
    }
}

void TranslatorVisitor::SHFL(const Instruction& insn) {
    const u32 opcode = insn.Bits(0, 12);
    const u32 dest = insn.Bits(16, 8);
    const IR::U32 src = R(insn.Bits(24, 8));
    const ShuffleMode mode = static_cast<ShuffleMode>(insn.Bits(58, 2));
    const u32 pred = opcode == 0xf89U ? 7U : insn.Bits(81, 3);

    const bool index_is_imm = opcode != 0x589U;
    const bool mask_is_imm = opcode != 0x989U;
    const u32 index_imm = insn.Bits(53, 5);
    const u32 mask_imm = insn.Bits(40, 13);

    const IR::U32 index = index_is_imm ? ir.Imm32(index_imm) : R(insn.Bits(32, 8));
    const IR::U32 mask = mask_is_imm ? ir.Imm32(mask_imm) : R(insn.Bits(64, 8));

    static constexpr u32 QuadMask = (28U << 8) | 3U;
    if (mask_is_imm && mask_imm == QuadMask && index_is_imm &&
        env.ShaderStage() == Stage::Fragment) {
        if (mode == ShuffleMode::IDX && index_imm <= 3U) {
            R(dest, ir.QuadBroadcast(src, ir.Imm32(index_imm)));
            SetP(pred, ir.Imm1(true));
            return;
        }
        if (mode == ShuffleMode::BFLY && index_imm >= 1U && index_imm <= 3U) {
            R(dest, ir.QuadSwap(src, ir.Imm32(index_imm - 1U)));
            SetP(pred, ir.Imm1(true));
            return;
        }
    }

    const IR::U32 result = RunShuffleOp(ir, src, index, mask, mode);
    SetP(pred, ir.GetInBoundsFromOp(result));
    R(dest, result);
}

void TranslatorVisitor::MATCH_ALL(const Instruction& insn) {
    const u32 source = insn.Bits(24, 8);
    const u32 target = insn.Bits(81, 3);
    const bool is_u64 = insn.Bits(73, 1) != 0U;

    const IR::U32 active = ir.SubgroupBallot(ir.Imm1(true));
    const IR::U32 lowest_bit = ir.BitwiseAnd(active, ir.INeg(active));
    const IR::U32 lowest_lane = ir.FindUMsb(lowest_bit);

    const IR::U32 w0 = R(source);
    const IR::U32 ref0 = ir.ShuffleIndex(w0, lowest_lane, ir.Imm32(31U), ir.Imm32(0U));
    IR::U1 eq = ir.IEqual(w0, ref0);
    if (is_u64) {
        const IR::U32 w1 = R(source + 1U);
        const IR::U32 ref1 = ir.ShuffleIndex(w1, lowest_lane, ir.Imm32(31U), ir.Imm32(0U));
        eq = ir.LogicalAnd(eq, ir.IEqual(w1, ref1));
    }
    SetP(target, ir.VoteAll(eq));
}

} // namespace Shader::Ampere
