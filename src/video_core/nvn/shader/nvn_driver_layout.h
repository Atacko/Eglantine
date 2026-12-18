// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#pragma once

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include <fmt/format.h>

#include "common/common_types.h"
#include "shader_recompiler/frontend/ampere/instruction.h"
#include "shader_recompiler/stage.h"

namespace VideoCommon::Nvn {

constexpr u32 DriverBank = 0;
constexpr u32 DriverBankBytes = 0x1000;
constexpr u32 ProgramBank = 1;
constexpr u32 HandleBank = 2;
constexpr u32 FirstUniformBank = 3;

constexpr u32 PushConstantBank = Shader::Ampere::PackedRootTableBank;
constexpr u32 PushConstantTableSize = Shader::Ampere::RootTableBytes;
constexpr u32 PushConstantTables = Shader::Ampere::RootTableCount;
constexpr u32 PushConstantBankSize = PushConstantTableSize * PushConstantTables;

constexpr u32 HandleStride = 8;
constexpr u32 CombinedHandleBase = 0x20;
constexpr u32 CombinedHandleEnd = 0x168;
constexpr u32 CombinedHandleSlots = (CombinedHandleEnd - CombinedHandleBase) / HandleStride;
constexpr u32 ImageHandleBase = 0x120;
constexpr u32 ImageHandleEnd = 0x160;
constexpr u32 ImageHandleSlots = (ImageHandleEnd - ImageHandleBase) / HandleStride;
constexpr u32 SeparateTextureBase = 0x168;
constexpr u32 SeparateTextureSlots = 128;
constexpr u32 SeparateSamplerBase = 0x568;
constexpr u32 SeparateSamplerSlots = 128;
constexpr u32 HandleBankEnd = 0x968;
static_assert(SeparateTextureBase + SeparateTextureSlots * HandleStride == SeparateSamplerBase);
static_assert(SeparateSamplerBase + SeparateSamplerSlots * HandleStride == HandleBankEnd);

constexpr u32 StorageBufferStride = 0x10;
constexpr u32 StorageBufferSlots = 16;

constexpr u32 DriverDrawIdOffset = 0x648;
constexpr u32 DriverMeshDimsOffset = 0x8e0;
constexpr u32 DriverMeshFirstOffset = 0xf40;
constexpr u32 DriverMeshIndirectOffset = 0xf44;
constexpr u32 DriverMeshIndirectTable = 0x1000;
constexpr u32 DriverMeshIndirectStride = 16;
constexpr u32 DriverBaseInstanceOffset = 0x644;

enum class ShaderStage : u8 { Vertex, Fragment, Geometry, TessControl, TessEval, Compute, Task, Mesh };
constexpr u32 ShaderStageCount = 8;

[[nodiscard]] constexpr Shader::Stage ToRecompilerStage(ShaderStage stage) noexcept {
    switch (stage) {
    case ShaderStage::Vertex:
        return Shader::Stage::VertexB;
    case ShaderStage::Fragment:
        return Shader::Stage::Fragment;
    case ShaderStage::Geometry:
        return Shader::Stage::Geometry;
    case ShaderStage::TessControl:
        return Shader::Stage::TessellationControl;
    case ShaderStage::TessEval:
        return Shader::Stage::TessellationEval;
    case ShaderStage::Compute:
        return Shader::Stage::Compute;
    case ShaderStage::Task:
        return Shader::Stage::Task;
    case ShaderStage::Mesh:
        return Shader::Stage::Mesh;
    }
    return Shader::Stage::VertexB;
}

[[nodiscard]] constexpr std::string_view StageName(ShaderStage stage) noexcept {
    switch (stage) {
    case ShaderStage::Vertex:
        return "vs";
    case ShaderStage::Fragment:
        return "fs";
    case ShaderStage::Geometry:
        return "gs";
    case ShaderStage::TessControl:
        return "tcs";
    case ShaderStage::TessEval:
        return "tes";
    case ShaderStage::Compute:
        return "cs";
    case ShaderStage::Task:
        return "task";
    case ShaderStage::Mesh:
        return "mesh";
    }
    return "?";
}

[[nodiscard]] constexpr std::optional<ShaderStage> StageFromSphType(u32 shader_type) noexcept {
    switch (shader_type) {
    case 1:
        return ShaderStage::Vertex;
    case 2:
        return ShaderStage::TessControl;
    case 3:
        return ShaderStage::TessEval;
    case 4:
        return ShaderStage::Geometry;
    case 5:
        return ShaderStage::Fragment;
    default:
        return std::nullopt;
    }
}

[[nodiscard]] constexpr u32 StorageBufferBase(ShaderStage stage) noexcept {
    switch (stage) {
    case ShaderStage::Vertex:
        return 0x110;
    case ShaderStage::TessControl:
        return 0x210;
    case ShaderStage::TessEval:
        return 0x310;
    case ShaderStage::Geometry:
        return 0x410;
    case ShaderStage::Fragment:
        return 0x510;
    case ShaderStage::Task:
        return 0x670;
    case ShaderStage::Mesh:
        return 0x770;
    case ShaderStage::Compute:
        return 0x310;
    }
    return 0;
}

[[nodiscard]] constexpr std::optional<u32> StorageBufferSlot(u32 base, u32 offset) noexcept {
    if (offset < base || (offset - base) % StorageBufferStride != 0) {
        return std::nullopt;
    }
    const u32 slot = (offset - base) / StorageBufferStride;
    if (slot >= StorageBufferSlots) {
        return std::nullopt;
    }
    return slot;
}

[[nodiscard]] constexpr std::optional<u32> StorageBufferSlot(ShaderStage stage,
                                                             u32 offset) noexcept {
    return StorageBufferSlot(StorageBufferBase(stage), offset);
}

[[nodiscard]] constexpr u32 TextureIdOf(u32 handle) noexcept {
    return handle & 0xFFFFF;
}
[[nodiscard]] constexpr u32 SamplerIdOf(u32 handle) noexcept {
    return handle >> 20;
}
[[nodiscard]] constexpr u32 MakeHandle(u32 texture_id, u32 sampler_id) noexcept {
    return (texture_id & 0xFFFFF) | (sampler_id << 20);
}
enum class HandleWordKind : u8 {
    Texture,
    SeparateSampler,
    Image,
};

[[nodiscard]] constexpr u64 RebaseHandleWord(u32 word, HandleWordKind kind, u32 texture_base,
                                             u32 sampler_base) noexcept {
    u64 texture_id = word & 0xFFFFF;
    u64 sampler_id = word >> 20;
    if (kind == HandleWordKind::SeparateSampler) {
        return sampler_id ? (sampler_id + sampler_base) << 20 : word;
    }
    if (texture_id) {
        texture_id += texture_base;
    }
    if (sampler_id && kind == HandleWordKind::Texture) {
        sampler_id += sampler_base;
    }
    return texture_id | sampler_id << 20;
}

[[nodiscard]] constexpr u32 SeparateSamplerWord(u32 sampler_id) noexcept {
    return sampler_id << 20;
}

enum class HandleSource : u8 {
    None,
    Combined,
    SeparateTexture,
    SeparateSampler,
    Image,
    UniformBuffer,
    ComputeTexture,
    ComputeImage,
    Program,
    Unsupported,
};

[[nodiscard]] constexpr std::string_view HandleSourceName(HandleSource source) noexcept {
    switch (source) {
    case HandleSource::None:
        return "none";
    case HandleSource::Combined:
        return "combined";
    case HandleSource::SeparateTexture:
        return "separate-texture";
    case HandleSource::SeparateSampler:
        return "separate-sampler";
    case HandleSource::Image:
        return "image";
    case HandleSource::UniformBuffer:
        return "uniform-buffer";
    case HandleSource::ComputeTexture:
        return "compute-texture";
    case HandleSource::ComputeImage:
        return "compute-image";
    case HandleSource::Program:
        return "program";
    case HandleSource::Unsupported:
        return "unsupported";
    }
    return "?";
}

enum class HandleWant : u8 { Texture, Image };

struct ComputeHandleTables {
    u32 texture_offset{};
    u32 texture_count{};
    u32 image_offset{};
    u32 image_count{};
    u32 separate_texture_offset{};
    u32 separate_texture_count{};
    u32 separate_sampler_offset{};
    u32 separate_sampler_count{};

    [[nodiscard]] constexpr bool IsSeparateSampler(u32 offset) const noexcept {
        return offset >= separate_sampler_offset &&
               offset < separate_sampler_offset + separate_sampler_count * HandleStride;
    }
};

struct HandleClassification {
    HandleSource source{HandleSource::Unsupported};
    u32 slot{};
    std::string reason;
};

[[nodiscard]] inline HandleClassification ClassifyHandleWord(
    u32 bank, u32 offset, HandleWant want, const ComputeHandleTables* compute = nullptr) {
    const auto unsupported = [](std::string reason) {
        return HandleClassification{HandleSource::Unsupported, 0, std::move(reason)};
    };
    if (bank >= FirstUniformBank) {
        return {HandleSource::UniformBuffer, bank - FirstUniformBank, {}};
    }
    if (bank == DriverBank) {
        if (compute == nullptr) {
            return unsupported("handle read from the driver bank");
        }
        struct Table {
            HandleSource source;
            u32 base;
            u32 count;
        };
        const std::array<Table, 4> tables{{
            {HandleSource::ComputeTexture, compute->texture_offset, compute->texture_count},
            {HandleSource::SeparateTexture, compute->separate_texture_offset,
             compute->separate_texture_count},
            {HandleSource::SeparateSampler, compute->separate_sampler_offset,
             compute->separate_sampler_count},
            {HandleSource::ComputeImage, compute->image_offset, compute->image_count},
        }};
        for (const Table& table : tables) {
            if (offset < table.base || offset >= table.base + table.count * HandleStride) {
                continue;
            }
            if ((offset - table.base) % HandleStride != 0) {
                return unsupported("misaligned compute handle offset");
            }
            return {table.source, (offset - table.base) / HandleStride, {}};
        }
        return unsupported(fmt::format(
            "compute handle outside the handle tables (textures {}x at {:#x}, separate textures "
            "{}x at {:#x}, separate samplers {}x at {:#x}, images {}x at {:#x})",
            compute->texture_count, compute->texture_offset, compute->separate_texture_count,
            compute->separate_texture_offset, compute->separate_sampler_count,
            compute->separate_sampler_offset, compute->image_count, compute->image_offset));
    }
    if (bank == ProgramBank) {
        return unsupported("handle read from the program constant bank");
    }
    if (offset % HandleStride != 0) {
        return unsupported("misaligned handle offset");
    }
    if (offset < CombinedHandleBase || offset >= HandleBankEnd) {
        return unsupported("handle offset outside the handle tables");
    }
    if (offset < ImageHandleBase) {
        if (want == HandleWant::Image) {
            return unsupported("image handle in the combined texture range");
        }
        return {HandleSource::Combined, (offset - CombinedHandleBase) / HandleStride, {}};
    }
    if (offset < CombinedHandleEnd) {
        if (want == HandleWant::Texture) {
            return {HandleSource::Combined, (offset - CombinedHandleBase) / HandleStride, {}};
        }
        if (offset >= ImageHandleEnd) {
            return unsupported("image handle slot out of range");
        }
        return {HandleSource::Image, (offset - ImageHandleBase) / HandleStride, {}};
    }
    if (want == HandleWant::Image) {
        return unsupported("image handle in the separate texture/sampler range");
    }
    if (offset < SeparateSamplerBase) {
        return {HandleSource::SeparateTexture, (offset - SeparateTextureBase) / HandleStride, {}};
    }
    return {HandleSource::SeparateSampler, (offset - SeparateSamplerBase) / HandleStride, {}};
}

}
