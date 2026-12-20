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

class AstcGpuDecoder {
public:
    struct Level {
        u32 level{};
        u32 layers{1};
        u32 columns{};
        u32 rows{};
        u64 offset{};
        u32 layer_stride{};
        u32 block_width{};
        u32 block_height{};
        u32 tile_height{};
        u32 tile_depth{};
        bool srgb{};
        bool native_tiling{true};

        [[nodiscard]] u32 TileRowTexels() const;
        [[nodiscard]] u64 TileRowBytes() const;
        [[nodiscard]] u64 InputBytes() const;

        [[nodiscard]] Level Slice(u32 first_layer, u32 count, u32 y, u32 height) const;
    };

    [[nodiscard]] static bool Supported(const Device& device);

    explicit AstcGpuDecoder(const Device& device);
    ~AstcGpuDecoder();

    [[nodiscard]] u64 OffsetAlignment() const {
        return offset_alignment;
    }

    static constexpr VkFormat VIEW_FORMAT = VK_FORMAT_A8B8G8R8_UNORM_PACK32;

    [[nodiscard]] std::vector<vk::ImageView> Record(vk::CommandBuffer cmd, VkBuffer input,
                                                     u64 input_offset, u64 input_size,
                                                     VkImage image,
                                                     std::span<const Level> levels) const;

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

class AstcBcTranscoder {
public:
    [[nodiscard]] static bool Supported(const Device& device);
    explicit AstcBcTranscoder(const Device& device);

    struct MipBatch {
        u32 levels{1};
        std::array<std::array<u32, 2>, 6> offsets{};
    };
    [[nodiscard]] static MipBatch PlanMips(std::span<const AstcGpuDecoder::Level> levels,
                                           std::span<const BcChunk> chunks, u64 input_bytes,
                                           u64 capacity, u32 block_bytes);

    [[nodiscard]] static u32 PlanLayers(std::span<const AstcGpuDecoder::Level> levels,
                                       std::span<const BcChunk> chunks, u64 input_bytes,
                                       u64 capacity, u32 block_bytes);

    [[nodiscard]] u64 ScratchBytes(std::span<const BcChunk> chunks, u32 block_bytes) const;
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

}
