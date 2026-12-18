// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright (C) 2018-2020 fincs (deko3d)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT AND Zlib

#pragma once

#include <optional>

#include "common/common_types.h"

namespace Vulkan::Nvn {

enum class TexTarget : s32 {
    Dim1D = 0,
    Dim2D = 1,
    Dim3D = 2,
    Dim1DArray = 3,
    Dim2DArray = 4,
    Dim2DMultisample = 5,
    Dim2DMultisampleArray = 6,
    Rectangle = 7,
    Cubemap = 8,
    CubemapArray = 9,
    Buffer = 10,
};

inline constexpr u32 CUBE_FACES = 6;

[[nodiscard]] constexpr u32 ViewLayerCount(TexTarget target, bool set_layers, u32 view_layers,
                                           u32 base_layer, u32 total_layers) noexcept {
    const u32 available = total_layers > base_layer ? total_layers - base_layer : 1;
    const u32 wanted = target == TexTarget::Cubemap       ? CUBE_FACES
                       : set_layers && view_layers != 0 ? view_layers
                                                        : total_layers;
    return wanted < available ? wanted : available;
}

namespace TexFlag {
constexpr s32 Image = 0x04;
constexpr s32 Compressible = 0x08;
constexpr s32 Linear = 0x10;
constexpr s32 Sparse = 0x20;
constexpr s32 LinearRenderTarget = 0x40;
constexpr s32 MinimalLayout = 0x200;
}

struct TextureLayoutDesc {
    s32 target{};
    s32 format{};
    s32 flags{};
    s32 samples{};
    u32 width{};
    u32 height{};
    u32 depth{};
    u32 levels{};
    u32 stride{};
    s32 pkg_block_h{};
    bool maxwell_gob_layout{};
};

struct TextureLayout {
    u64 size{};
    u64 layer_size{};
    u32 align{};
    u32 layers{};
    u32 bytes_per_block{};
    u32 tile_h{};
    u32 tile_d{};
};

struct BlockInfo {
    u32 bytes{};
    u32 width{1};
    u32 height{1};
};

BlockInfo FormatBlockInfo(s32 format);

TextureLayout ComputeTextureLayout(const TextureLayoutDesc& desc);

u64 TextureLevelOffset(const TextureLayoutDesc& desc, u32 level);

u32 TextureLevelGobs(const TextureLayoutDesc& desc, u32 level);

void TextureLevelTiles(const TextureLayoutDesc& desc, u32 level, u32& tile_h, u32& tile_d);

bool IsLinearStorage(const TextureLayoutDesc& desc);

bool IsBlockView(s32 texture_format, s32 view_format);

struct BlockViewAlias {
    TextureLayoutDesc desc;
    u64 offset{};
};

std::optional<BlockViewAlias> BlockViewAliasOf(const TextureLayoutDesc& base, s32 view_format,
                                               u32 level, u32 layer);

struct SparseShape {
    u32 tile_cols{};
    u32 tile_rows{};
    u32 tile_h{};
    u32 tiled_levels{};
};

std::optional<SparseShape> SparseTileShape(const TextureLayoutDesc& desc, u32 levels);

}
