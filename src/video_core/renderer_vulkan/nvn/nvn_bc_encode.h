// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <memory>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "video_core/renderer_vulkan/nvn/nvn_format.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
class MemoryAllocator;
}

namespace Vulkan::Nvn {

inline constexpr u32 BC7_QUALITY_MAX = 2;
inline constexpr u32 BC7_QUALITY_DEFAULT = 1;

[[nodiscard]] u32 ParseBc7Quality(const char* text);

enum class BcBlocks : u32 {
    Bc1 = 0,
    Bc3 = 1,
    Bc4 = 2,
    Bc5 = 3,
    Bc1Opaque = 4,
};

[[nodiscard]] BcBlocks BcBlocksOf(AstcStandin standin, bool opaque);

class BcGpuEncoder {
public:
    static constexpr VkFormat SOURCE_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;

    [[nodiscard]] static bool Supported(const Device& device);

    [[nodiscard]] static bool SupportsBc7(const Device& device);

    [[nodiscard]] static bool SupportsBc45(const Device& device);

    explicit BcGpuEncoder(const Device& device, bool bc7 = false,
                          std::span<const u32> bc_code = {});
    ~BcGpuEncoder();

    void Record(vk::CommandBuffer cmd, VkImageView source, u32 width, u32 height, u32 layers,
                BcBlocks blocks, bool refine, VkBuffer output, u64 output_size) const;

    void RecordBc7(vk::CommandBuffer cmd, VkImageView source, u32 width, u32 height, u32 layers,
                   u32 quality, VkBuffer modes, u64 modes_size, VkBuffer output,
                   u64 output_size) const;

    void RecordCopy(vk::CommandBuffer cmd, VkImageView source, VkImageView destination,
                    VkImageView scratch, std::array<s32, 2> source_origin,
                    std::array<s32, 2> destination_origin, std::array<s32, 2> block_origin,
                    std::array<s32, 2> copy_size, std::array<s32, 2> scratch_size, u32 layers);

    [[nodiscard]] bool HasBc7() const {
        return static_cast<bool>(bc7_pipelines[0]);
    }

private:
    const Device& device;
    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::ShaderModule module;
    vk::Pipeline pipeline;
    vk::Pipeline pipeline_refined;

    vk::DescriptorSetLayout copy_set_layout;
    vk::PipelineLayout copy_pipeline_layout;
    vk::ShaderModule copy_module;
    vk::Pipeline copy_pipeline;

    vk::DescriptorSetLayout bc7_set_layout;
    vk::PipelineLayout bc7_pipeline_layout;
    vk::ShaderModule bc7_module;
    std::array<vk::Pipeline, 3> bc7_pipelines;
};

struct BcScratch {
    vk::Image image;
    vk::ImageView view;
    vk::Buffer blocks;
    vk::Buffer modes;
    u32 width{};
    u32 height{};
    u32 layers{};

    [[nodiscard]] bool Fits(u32 w, u32 h, u32 l, bool bc7 = false) const {
        return w <= width && h <= height && l <= layers && (!bc7 || modes);
    }
};

struct BcUploadTimes {
    static constexpr u32 CAPACITY = 128;
    struct Upload {
        u32 width{};
        u32 height{};
        u32 layers{};
        u32 levels{};
        s32 format{};
        u64 bytes{};
        const char* kind{};
    };
    vk::QueryPool pool;
    std::vector<Upload> uploads;
};

inline constexpr u64 BC_TIMED_LOG_BYTES = u64{16} << 20;

[[nodiscard]] std::shared_ptr<BcScratch> MakeBcScratch(const Device& device,
                                                       const MemoryAllocator& allocator, u32 width,
                                                       u32 height, u32 layers, bool bc7 = false);

[[nodiscard]] constexpr u64 BcBlocksSize(u32 width, u32 height, u32 layers, u32 block_bytes) {
    return u64{(width + 3) / 4} * ((height + 3) / 4) * layers * block_bytes;
}

inline constexpr u64 BC_SCRATCH_BUDGET = u64{64} << 20;

struct BcChunk {
    u32 level{};
    u32 first_layer{};
    u32 layers{1};
    u32 width{};
    u32 height{};
    u32 x{};
    u32 y{};
};

[[nodiscard]] std::vector<BcChunk> SplitBcLayers(u32 level, u32 first_layer, u32 layers, u32 width,
                                                 u32 height, u32 x = 0, u32 y = 0);

[[nodiscard]] std::vector<BcChunk> SplitBcUpload(u32 level, u32 first_layer, u32 layers, u32 width,
                                                 u32 height, u32 row_alignment);

[[nodiscard]] constexpr bool BcRegionAligned(u32 x, u32 y, u32 width, u32 height, u32 level_width,
                                             u32 level_height) {
    return x % 4 == 0 && y % 4 == 0 && (width % 4 == 0 || x + width == level_width) &&
           (height % 4 == 0 || y + height == level_height);
}

}
