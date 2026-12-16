// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

#include "common/common_types.h"
#include "video_core/host_shaders/nvn_astc_bc_comp_spv.h"
#include "video_core/host_shaders/nvn_astc_decoder_comp_spv.h"
#include "video_core/renderer_vulkan/nvn/nvn_astc_gpu.h"
#include "video_core/renderer_vulkan/nvn/nvn_bc_encode.h"
#include "video_core/renderer_vulkan/vk_compute_pass.h"
#include "video_core/textures/decoders.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan::Nvn {
namespace {

/// The push constant block of astc_decoder.comp.
struct PushConstants {
    std::array<u32, 2> block_dims;
    u32 layer_stride;
    u32 block_size;
    u32 x_shift;
    u32 block_height;
    u32 block_height_mask;
    u32 native_tiling;
    u32 srgb;
};
static_assert(sizeof(PushConstants) == 36);

struct DirectBcConstants {
    AstcBcPushConstants geometry;
    BcBlocks mode;
    AstcBcTranscoder::MipBatch mips;
};
static_assert(sizeof(DirectBcConstants) == 128);
static_assert(offsetof(DirectBcConstants, mips) == 76);

constexpr u32 BINDING_INPUT = 0;
constexpr u32 BINDING_OUTPUT = 1;

/// ASTC blocks are 16 bytes; the stride of a row of blocks decides how many GOBs a tile row has.
constexpr u32 ASTC_BLOCK_BYTES = 16;

} // Anonymous namespace

u32 AstcGpuDecoder::Level::TileRowTexels() const {
    return block_height << (Tegra::Texture::GOB_SIZE_Y_SHIFT + tile_height);
}

u64 AstcGpuDecoder::Level::TileRowBytes() const {
    const u32 stride = columns * ASTC_BLOCK_BYTES;
    const u32 gobs_in_x =
        (stride + Tegra::Texture::GOB_SIZE_X - 1) >> Tegra::Texture::GOB_SIZE_X_SHIFT;
    return u64{gobs_in_x} << (Tegra::Texture::GOB_SIZE_SHIFT + tile_height + tile_depth);
}

u64 AstcGpuDecoder::Level::InputBytes() const {
    const u32 shift = Tegra::Texture::GOB_SIZE_Y_SHIFT + tile_height;
    const u32 tile_rows = (rows + (1u << shift) - 1) >> shift;
    return u64{layers - 1} * layer_stride + tile_rows * TileRowBytes();
}

AstcGpuDecoder::Level AstcGpuDecoder::Level::Slice(u32 first_layer, u32 count, u32 y,
                                                   u32 height) const {
    Level part = *this;
    part.level = 0;
    part.layers = count;
    part.offset += u64{first_layer} * layer_stride + (y / TileRowTexels()) * TileRowBytes();
    part.rows = (height + block_height - 1) / block_height;
    return part;
}

bool AstcGpuDecoder::Supported(const Device& device) {
    static const bool disabled = [] {
        const char* value = std::getenv("EDEN_NX2_NVN_NO_ASTC_GPU");
        return value != nullptr && *value != '\0' && std::strcmp(value, "0") != 0;
    }();
    if (disabled || !device.IsKhrPushDescriptorSupported() || device.MaxPushDescriptors() < 2) {
        return false;
    }
    return device.IsFormatSupported(VIEW_FORMAT, VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT,
                                    FormatType::Optimal);
}

AstcGpuDecoder::AstcGpuDecoder(const Device& device_) : device{device_} {
    offset_alignment = (std::max)(device.GetStorageBufferAlignment(), u64{16});
    max_range = device.GetMaxStorageBufferRange();
    const vk::Device& logical = device.GetLogical();
    const std::array<VkDescriptorSetLayoutBinding, 2> bindings{{
        {
            .binding = BINDING_INPUT,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .pImmutableSamplers = nullptr,
        },
        {
            .binding = BINDING_OUTPUT,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
            .pImmutableSamplers = nullptr,
        },
    }};
    set_layout = logical.CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    });
    const VkPushConstantRange push_range{
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    pipeline_layout = logical.CreatePipelineLayout({
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .setLayoutCount = 1,
        .pSetLayouts = set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &push_range,
    });
    const std::span<const u32> code = NVN_ASTC_DECODER_COMP_SPV;
    module = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .pNext = nullptr,
        .flags = 0,
        .codeSize = static_cast<u32>(code.size_bytes()),
        .pCode = code.data(),
    });
    pipeline = logical.CreateComputePipeline(
        VkComputePipelineCreateInfo{
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .pNext = nullptr,
            .flags = 0,
            .stage{
                .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                .module = *module,
                .pName = "main",
                .pSpecializationInfo = nullptr,
            },
            .layout = *pipeline_layout,
            .basePipelineHandle = {},
            .basePipelineIndex = 0,
        },
        // The decoder is compiled on NvnAstcInit while the replay and present threads create their
        // own pipelines. VkPipelineCache is externally synchronized, so the shared static cache
        // cannot be used here without serializing all of them. This one small pipeline does not
        // justify that lock (or its contention with the game's pipeline preloading).
        VK_NULL_HANDLE);
}

AstcGpuDecoder::~AstcGpuDecoder() = default;

void AstcGpuDecoder::DispatchLevel(vk::CommandBuffer cmd, VkBuffer input, u64 input_offset,
                                   u64 input_size, VkImageView view, const Level& level) const {
    const u64 binding_offset = input_offset + level.offset;
    const VkDescriptorBufferInfo buffer_info{
        .buffer = input,
        .offset = binding_offset,
        .range = (std::min)(input_size - level.offset, max_range),
    };
    const VkDescriptorImageInfo image_info{
        .sampler = VK_NULL_HANDLE,
        .imageView = view,
        .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
    };
    const std::array<VkWriteDescriptorSet, 2> writes{{
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = BINDING_INPUT,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
            .pImageInfo = nullptr,
            .pBufferInfo = &buffer_info,
            .pTexelBufferView = nullptr,
        },
        {
            .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .pNext = nullptr,
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = BINDING_OUTPUT,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            .pImageInfo = &image_info,
            .pBufferInfo = nullptr,
            .pTexelBufferView = nullptr,
        },
    }};
    cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline_layout, 0, writes);
    // The shader's addressing is block_linear_unswizzle_2d's: a row of blocks is `stride`
    // bytes (rounded up to whole 64-byte GOB columns), a tile is 2^tile_height GOBs tall.
    const u32 x_shift = Tegra::Texture::GOB_SIZE_SHIFT + level.tile_height + level.tile_depth;
    const PushConstants constants{
        .block_dims = {level.block_width, level.block_height},
        .layer_stride = level.layer_stride,
        .block_size = static_cast<u32>(level.TileRowBytes()),
        .x_shift = x_shift,
        .block_height = level.tile_height,
        .block_height_mask = (1u << level.tile_height) - 1u,
        .native_tiling = 1,
        .srgb = level.srgb,
    };
    cmd.PushConstants(*pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, constants);
    cmd.Dispatch((level.columns + 7) / 8, (level.rows + 7) / 8, level.layers);
}

void AstcGpuDecoder::RecordWithView(vk::CommandBuffer cmd, VkBuffer input, u64 input_offset,
                                    u64 input_size, VkImageView view, const Level& level) const {
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    DispatchLevel(cmd, input, input_offset, input_size, view, level);
}

std::vector<vk::ImageView> AstcGpuDecoder::Record(vk::CommandBuffer cmd, VkBuffer input,
                                                  u64 input_offset, u64 input_size, VkImage image,
                                                  std::span<const Level> levels) const {
    static constexpr VkImageViewUsageCreateInfo STORAGE_USAGE{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,
        .pNext = nullptr,
        .usage = VK_IMAGE_USAGE_STORAGE_BIT,
    };
    std::vector<vk::ImageView> views;
    views.reserve(levels.size());
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    for (const Level& level : levels) {
        views.push_back(device.GetLogical().CreateImageView({
            .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .pNext = &STORAGE_USAGE,
            .flags = 0,
            .image = image,
            .viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY,
            .format = VIEW_FORMAT,
            .components{
                .r = VK_COMPONENT_SWIZZLE_IDENTITY,
                .g = VK_COMPONENT_SWIZZLE_IDENTITY,
                .b = VK_COMPONENT_SWIZZLE_IDENTITY,
                .a = VK_COMPONENT_SWIZZLE_IDENTITY,
            },
            .subresourceRange{
                .aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel = level.level,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = VK_REMAINING_ARRAY_LAYERS,
            },
        }));
        DispatchLevel(cmd, input, input_offset, input_size, *views.back(), level);
    }
    return views;
}

bool AstcBcTranscoder::Supported(const Device& device) {
    // The proprietary AMD driver produces incorrect blocks in the fused shader (#969).
    // Keep the same restriction as TextureCacheRuntime, including support for RADV.
    return device.GetDriverID() != VK_DRIVER_ID_AMD_PROPRIETARY &&
           AstcGpuDecoder::Supported(device) && BcGpuEncoder::Supported(device);
}

AstcBcTranscoder::AstcBcTranscoder(const Device& device)
    : max_range{device.GetMaxStorageBufferRange()} {
    const auto& logical = device.GetLogical();
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    for (u32 i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                       .descriptorCount = 1,
                       .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT};
    }
    set_layout = logical.CreateDescriptorSetLayout({
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    });
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(DirectBcConstants)};
    pipeline_layout = logical.CreatePipelineLayout({
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = set_layout.address(),
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &range,
    });
    const auto shader = logical.CreateShaderModule({
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = sizeof(NVN_ASTC_BC_COMP_SPV),
        .pCode = NVN_ASTC_BC_COMP_SPV,
    });
    pipeline = logical.CreateComputePipeline(
        {
            .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
            .stage = {.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
                      .stage = VK_SHADER_STAGE_COMPUTE_BIT,
                      .module = *shader,
                      .pName = "main"},
            .layout = *pipeline_layout,
        },
        VK_NULL_HANDLE);
}

AstcBcTranscoder::MipBatch AstcBcTranscoder::PlanMips(
    std::span<const AstcGpuDecoder::Level> levels, std::span<const BcChunk> chunks,
    u64 input_bytes, u64 capacity, u32 block_bytes) {
    MipBatch batch;
    if (levels.empty() || chunks.empty()) {
        return batch;
    }
    const auto& base = levels.front();
    const auto& first = chunks.front();
    const auto matches = [](const AstcGpuDecoder::Level& level, const BcChunk& chunk) {
        return level.block_width && level.block_height &&
               (chunk.width + level.block_width - 1) / level.block_width == level.columns &&
               (chunk.height + level.block_height - 1) / level.block_height == level.rows;
    };
    const bool whole = ((base.block_width | base.block_height) & 3U) == 0;
    // All input blocks are in the first GOB row, so the row stride can differ.
    // The other address parameters must agree. Leave bands, split layers and
    // irregular chains on their original independent dispatches.
    const u64 work = whole ? u64{base.columns} * base.rows
                           : BcBlocksSize(first.width, first.height, 1, 1);
    if (work > 64 || base.rows > 8 || !work || first.x || first.y ||
        !matches(base, first) || base.InputBytes() > input_bytes ||
        first.first_layer || first.layers != base.layers) {
        return batch;
    }
    const size_t limit = (std::min)({levels.size(), chunks.size(), 1 + batch.offsets.size()});
    u64 packed = BcBlocksSize(first.width, first.height, first.layers, block_bytes);
    for (size_t i = 1; i < limit; ++i) {
        const auto& level = levels[i];
        const auto& chunk = chunks[i];
        if (chunk.level != first.level + i || !matches(level, chunk) ||
            chunk.x || chunk.y || chunk.first_layer ||
            chunk.layers != first.layers || level.layers != base.layers ||
            chunk.width != (std::max)(1U, first.width >> i) ||
            chunk.height != (std::max)(1U, first.height >> i) ||
            level.block_width != base.block_width || level.block_height != base.block_height ||
            level.layer_stride != base.layer_stride || level.srgb != base.srgb ||
            level.tile_height != base.tile_height || level.tile_depth != base.tile_depth ||
            level.rows > 8 || level.offset < base.offset || (level.offset - base.offset) % 16) {
            break;
        }
        const u64 start = level.offset - base.offset;
        const u64 size = BcBlocksSize(chunk.width, chunk.height, chunk.layers, block_bytes);
        const u64 limit_bytes = (std::min)(input_bytes, u64{1} << 32);
        if (start >= limit_bytes || level.InputBytes() > limit_bytes - start ||
            packed > capacity || size > capacity - packed) {
            break;
        }
        batch.offsets[i - 1] = {static_cast<u32>(start / 16), static_cast<u32>(packed / 8)};
        packed += size;
        ++batch.levels;
    }
    return batch;
}

u32 AstcBcTranscoder::PlanLayers(std::span<const AstcGpuDecoder::Level> levels,
                                   std::span<const BcChunk> chunks, u64 input_bytes,
                                   u64 capacity, u32 block_bytes) {
    const size_t count = (std::min)(levels.size(), chunks.size());
    if (count < 2) {
        return 1;
    }
    const auto& base = levels.front();
    const auto& region = chunks.front();
    if (base.layers != 1 || region.layers != 1 || !base.layer_stride ||
        levels[1].offset != base.offset + base.layer_stride) {
        return 1;
    }
    const u64 bytes = BcBlocksSize(region.width, region.height, 1, block_bytes);
    const u64 extent = base.InputBytes();
    if (!bytes || !extent || extent > base.layer_stride) {
        return 1;
    }
    const u64 limit = (std::min)(input_bytes, u64{1} << 32);
    u32 n = 1;
    while (n < count && n < 65535 && (n + 1) * bytes <= capacity) {
        const auto& next = levels[n];
        const u64 delta = u64{n} * base.layer_stride;
        if (delta + extent > limit || next.offset != base.offset + delta ||
            next.layers != 1 || chunks[n].layers != 1 ||
            next.columns != base.columns || next.rows != base.rows ||
            next.block_width != base.block_width || next.block_height != base.block_height ||
            next.tile_height != base.tile_height || next.tile_depth != base.tile_depth ||
            next.srgb != base.srgb || chunks[n].width != region.width ||
            chunks[n].height != region.height) {
            break;
        }
        ++n;
    }
    return n;
}

u64 AstcBcTranscoder::ScratchBytes(std::span<const BcChunk> chunks, u32 block_bytes) const {
    // Match the untile scratch limit so the buffer can return to the same free list.
    const u64 limit = (std::min)(max_range, u64{32} << 20);
    u64 total = 0;
    for (const auto& chunk : chunks) {
        const u64 size = BcBlocksSize(chunk.width, chunk.height, chunk.layers, block_bytes);
        if (size > limit) {
            return 0;
        }
        total = (std::min)(total + size, limit);
    }
    return total;
}

bool AstcBcTranscoder::Record(vk::CommandBuffer cmd, VkDescriptorBufferInfo input,
                              VkBuffer scratch, u64 capacity, bool reuse, VkImage destination,
                              BcBlocks mode, u32 block_bytes,
                              std::span<const AstcGpuDecoder::Level> levels,
                              std::span<const BcChunk> chunks, u64 scratch_offset) const {
    if (levels.size() != chunks.size() || chunks.empty() || !capacity || capacity > max_range) {
        return false;
    }
    for (size_t i = 0; i < chunks.size(); ++i) {
        const auto& chunk = chunks[i];
        if (levels[i].offset >= input.range ||
            BcBlocksSize(chunk.width, chunk.height, chunk.layers, block_bytes) > capacity) {
            return false;
        }
    }
    cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
    const VkDescriptorBufferInfo output{scratch, scratch_offset, capacity};
    std::array<VkBufferImageCopy, 32> regions;
    for (size_t i = 0; i < chunks.size();) {
        if (reuse) {
            // Finish reading the previous batch before the next batch overwrites its blocks.
            cmd.PipelineBarrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                0, VkMemoryBarrier{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                                   .srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
                                                   .dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT});
        }
        u64 offset = 0;
        size_t count = 0;
        while (i < chunks.size() && count < regions.size()) {
            const auto& chunk = chunks[i];
            const auto& part = levels[i];
            const u64 size = BcBlocksSize(chunk.width, chunk.height, chunk.layers, block_bytes);
            if (offset + size > capacity) {
                break;
            }
            const VkDescriptorBufferInfo source{
                input.buffer, input.offset + part.offset, (std::min)(input.range - part.offset, max_range)};
            std::array<VkWriteDescriptorSet, 2> writes{};
            for (u32 binding = 0; binding < writes.size(); ++binding) {
                writes[binding] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                   .dstBinding = binding,
                                   .descriptorCount = 1,
                                   .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                   .pBufferInfo = binding == BINDING_INPUT ? &source : &output};
            }
            cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline_layout, 0, writes);
            const u32 bw = part.block_width;
            const u32 bh = part.block_height;
            const size_t limit = (std::min)(regions.size() - count, chunks.size() - i);
            const auto remaining = levels.subspan(i, limit);
            const auto copies = chunks.subspan(i, limit);
            const auto mips = PlanMips(remaining, copies, source.range, capacity - offset, block_bytes);
            const u32 slices = mips.levels == 1
                                   ? PlanLayers(remaining, copies, source.range,
                                                capacity - offset, block_bytes)
                                   : 1;
            const DirectBcConstants constants{
                .geometry = {
                    .width = chunk.width,
                    .height = chunk.height,
                    .blocks_x = part.columns,
                    .blocks_y = part.rows,
                    .srgb = part.srgb,
                    .block_w = bw,
                    .block_h = bh,
                    .recip_w = ((1U << 18) + bw - 1) / bw,
                    .recip_h = ((1U << 18) + bh - 1) / bh,
                    .infill_ds = (1024U + bw / 2U) / (bw - 1U),
                    .infill_dt = (1024U + bh / 2U) / (bh - 1U),
                    .layer_stride = part.layer_stride,
                    .block_size = static_cast<u32>(part.TileRowBytes()),
                    .x_shift = Tegra::Texture::GOB_SIZE_SHIFT + part.tile_height + part.tile_depth,
                    .block_height = part.tile_height,
                    .block_height_mask = (1U << part.tile_height) - 1U,
                    .native_tiling = 1,
                    .out_offset = static_cast<u32>(offset / 8),
                },
                .mode = mode,
                .mips = mips,
            };
            cmd.PushConstants(*pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, constants);
            if (mips.levels > 1) {
                cmd.Dispatch(1, mips.levels, part.layers);
            } else {
                const bool whole_blocks = ((bw | bh) & 3U) == 0;
                const u32 columns = whole_blocks ? part.columns : (chunk.width + 3) / 4;
                const u32 rows = whole_blocks ? part.rows : (chunk.height + 3) / 4;
                // Match the 8x8 group of the NVN variant. Narrow levels share
                // lanes across rows instead of launching a wave per short row.
                cmd.Dispatch((columns + 7) / 8, (rows + 7) / 8, part.layers * slices);
            }
            const u32 copy_count = (std::max)(slices, mips.levels);
            for (u32 j = 0; j < copy_count; ++j) {
                const auto& region = chunks[i++];
                regions[count++] = {
                    .bufferOffset = scratch_offset + offset,
                    .imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, region.level,
                                         region.first_layer, region.layers},
                    .imageOffset = {static_cast<s32>(region.x), static_cast<s32>(region.y), 0},
                    .imageExtent = {region.width, region.height, 1},
                };
                offset += BcBlocksSize(region.width, region.height, region.layers, block_bytes);
            }
        }
        DEBUG_ASSERT(count != 0);
        cmd.PipelineBarrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                            VkMemoryBarrier{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                                            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                                            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT});
        cmd.CopyBufferToImage(scratch, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              {regions.data(), count});
        reuse = true;
    }
    return true;
}

} // namespace Vulkan::Nvn
