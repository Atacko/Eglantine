// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

/// Decodes block-linear ASTC texture bytes straight from a storage buffer into the levels of an
/// RGBA8 image, on the GPU (the legacy path's `astc_decoder.comp`, the same shader the default
/// `accelerate_astc = Gpu` runs). The replay thread only records dispatches: nothing is decoded,
/// unswizzled or copied on the CPU, and the input is the guest's own bytes (an imported pool).
class AstcGpuDecoder {
public:
    /// One mip level of a storage (all its layers are one dispatch).
    struct Level {
        u32 level{};
        u32 layers{1};
        u32 columns{};      ///< blocks per row
        u32 rows{};         ///< block rows
        u64 offset{};       ///< bytes from the start of the input range to this level of layer 0
        u32 layer_stride{}; ///< bytes between layers
        u32 block_width{};  ///< texels per block
        u32 block_height{};
        u32 tile_height{};  ///< log2 of the GOBs per tile row (the level's block height)
        u32 tile_depth{};
        bool srgb{};

        /// A tile row is the smallest vertical step that preserves the block-linear addressing.
        [[nodiscard]] u32 TileRowTexels() const;
        [[nodiscard]] u64 TileRowBytes() const;
        [[nodiscard]] u64 InputBytes() const;

        /// Rebase consecutive layers starting on a tile row to mip zero of the scratch image.
        [[nodiscard]] Level Slice(u32 first_layer, u32 count, u32 y, u32 height) const;
    };

    /// True when the device can run the decoder (push descriptors, a storable RGBA8 format) and
    /// `EDEN_NX2_NVN_NO_ASTC_GPU` is not set.
    [[nodiscard]] static bool Supported(const Device& device);

    explicit AstcGpuDecoder(const Device& device);
    ~AstcGpuDecoder();

    /// Alignment of the input range offsets (minStorageBufferOffsetAlignment).
    [[nodiscard]] u64 OffsetAlignment() const {
        return offset_alignment;
    }

    /// Format of the storage image views the decoder writes through.
    static constexpr VkFormat VIEW_FORMAT = VK_FORMAT_A8B8G8R8_UNORM_PACK32;

    /// Records the dispatches into `cmd` (outside a render pass). `image` must be in GENERAL
    /// layout with STORAGE usage (extended usage for sRGB images). `input` is bound from
    /// `input_offset + level.offset`, `input_size` bytes in all are readable from `input_offset`.
    /// Returns the image views, which must outlive the command buffer's execution.
    [[nodiscard]] std::vector<vk::ImageView> Record(vk::CommandBuffer cmd, VkBuffer input,
                                                     u64 input_offset, u64 input_size,
                                                     VkImage image,
                                                     std::span<const Level> levels) const;

    /// Records a single level dispatch into `cmd` (outside a render pass) using an existing
    /// GENERAL RGBA8 storage view (2D array), including the BC encoder's shared scratch view.
    void RecordWithView(vk::CommandBuffer cmd, VkBuffer input, u64 input_offset, u64 input_size,
                        VkImageView view, const Level& level) const;

private:
    void DispatchLevel(vk::CommandBuffer cmd, VkBuffer input, u64 input_offset, u64 input_size,
                       VkImageView view, const Level& level) const;
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    u64 offset_alignment{16};
    u64 max_range{};
};

struct BcChunk;
enum class BcBlocks : u32;

/// Decode tiled ASTC directly into a temporary BC buffer. A whole batch of levels
/// can share the buffer and a single transfer, without an intermediate RGBA image.
class AstcBcTranscoder {
public:
    [[nodiscard]] static bool Supported(const Device& device);
    explicit AstcBcTranscoder(const Device& device);

    // A single 64-thread workgroup per level of a small mip chain. The first level
    // uses the descriptor base and the ordinary output offset. Each subsequent pair
    // is relative to those bases, in 16-byte ASTC and 8-byte BC units respectively.
    struct MipBatch {
        u32 levels{1};
        std::array<std::array<u32, 2>, 6> offsets{};
    };
    [[nodiscard]] static MipBatch PlanMips(std::span<const AstcGpuDecoder::Level> levels,
                                           std::span<const BcChunk> chunks, u64 input_bytes,
                                           u64 capacity, u32 block_bytes);

    /// Consecutive single-layer inputs can share a dispatch even when their copies
    /// land in different tiles, layers or levels of the destination.
    [[nodiscard]] static u32 PlanLayers(std::span<const AstcGpuDecoder::Level> levels,
                                       std::span<const BcChunk> chunks, u64 input_bytes,
                                       u64 capacity, u32 block_bytes);

    /// The required size of the reusable storage buffer, or zero for an oversized chunk.
    [[nodiscard]] u64 ScratchBytes(std::span<const BcChunk> chunks, u32 block_bytes) const;
    /// The destination must already be in TRANSFER_DST_OPTIMAL. The final consumer of the
    /// scratch buffer is a transfer read, just as for the untile shader.
    /// Returns false without recording if a chunk does not fit.
    [[nodiscard]] bool Record(vk::CommandBuffer cmd, VkDescriptorBufferInfo input, VkBuffer scratch,
                              u64 capacity, bool reuse, VkImage destination, BcBlocks mode,
                              u32 block_bytes, std::span<const AstcGpuDecoder::Level> levels,
                              std::span<const BcChunk> chunks, u64 scratch_offset = 0) const;

private:
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::Pipeline pipeline;
    u64 max_range{};
};

} // namespace Vulkan::Nvn
