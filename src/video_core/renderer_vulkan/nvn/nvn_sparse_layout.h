// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT


#pragma once

#include <algorithm>
#include <optional>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/nvn/nvn_impl.h"
#include "video_core/renderer_vulkan/nvn/nvn_upload.h"

namespace Vulkan::Nvn {

inline constexpr u64 SPARSE_TILE_BYTES = 0x10000;

struct SparseLevel {
    u32 width{};
    u32 height{};
    u32 tiles_x{};
    u32 tiles_y{};
    u32 first_tile{};
    u64 offset{};
};

struct SparseTileRef {
    u32 layer{};
    u32 level{};
    u32 x{};
    u32 y{};
};

struct SparseRect {
    u32 x{};
    u32 y{};
    u32 width{};
    u32 height{};
};

struct SparseLayout {
    SparseShape shape;
    BlockInfo block;
    u32 layers{};
    u32 levels{};
    u64 layer_size{};
    u64 tail_offset{};
    u32 tiles_per_layer{};
    u32 tile_width{};
    u32 tile_height{};
    std::vector<SparseLevel> level;

    [[nodiscard]] u32 TileCount() const noexcept {
        return layers * tiles_per_layer;
    }
    [[nodiscard]] bool HasTail() const noexcept {
        return tail_offset < layer_size && level.size() < levels;
    }
    [[nodiscard]] u64 TailSize() const noexcept {
        return layer_size - tail_offset;
    }
    [[nodiscard]] SparseTileRef Tile(u32 id) const;
    [[nodiscard]] u64 TileOffset(u32 id) const;
    [[nodiscard]] SparseRect TileRect(const SparseTileRef& ref) const;
    template <typename TileFn, typename TailFn>
    void ForEachUnit(u64 begin, u64 end, TileFn&& tile, TailFn&& tail) const {
        end = (std::min)(end, static_cast<u64>(layers) * layer_size);
        if (begin >= end) {
            return;
        }
        for (u64 layer = begin / layer_size; layer * layer_size < end; ++layer) {
            const u64 base = layer * layer_size;
            const u64 from = (std::max)(begin, base) - base;
            const u64 to = (std::min)(end, base + layer_size) - base;
            if (from < tail_offset) {
                const u64 last = (std::min)(to, tail_offset) - 1;
                for (u64 index = from / SPARSE_TILE_BYTES; index <= last / SPARSE_TILE_BYTES;
                     ++index) {
                    tile(static_cast<u32>(layer * tiles_per_layer + index));
                }
            }
            if (to > tail_offset && HasTail()) {
                tail(static_cast<u32>(layer));
            }
        }
    }
};

[[nodiscard]] std::optional<SparseLayout> BuildSparseLayout(const Storage& s);

[[nodiscard]] u64 SparseTileStagingBytes(const Storage& s, const SparseLayout& layout);

void DecodeSparseTile(const Storage& s, const SparseLayout& layout,
                      std::span<const u8> guest, std::span<u8> out,
                      bool parallel = true);

[[nodiscard]] UploadPlan PlanSparseTail(const Storage& s, const SparseLayout& layout);

}
