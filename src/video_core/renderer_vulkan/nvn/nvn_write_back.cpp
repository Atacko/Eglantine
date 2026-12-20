// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>

#include "common/assert.h"
#include "common/logging.h"
#include "video_core/host_shaders/nvn_wb_merge_comp_spv.h"
#include "video_core/host_shaders/nvn_wb_merge_subgroup_comp_spv.h"
#include "video_core/renderer_vulkan/nvn/nvn_command_stream.h"
#include "video_core/renderer_vulkan/nvn/nvn_write_back.h"
#include "video_core/vulkan_common/vulkan_device.h"

namespace Vulkan::Nvn {
namespace {

struct PushConstants {
    u32 result_word;
    u32 snapshot_word;
    u32 guest_word;
    u32 words;
    u32 head_mask;
    u32 tail_mask;
    u32 stat_slot;
    u32 line_phase;
    u32 flags;
};
static_assert(sizeof(PushConstants) == 36);

constexpr u32 FLAG_LINES = 1;
constexpr u32 MAX_UNIT_WORDS = 32;

constexpr u32 GROUP_SIZE = 256;
constexpr u64 MAX_GROUPS_X = 65535;
constexpr u64 MAX_PART_BYTES = (MAX_GROUPS_X * GROUP_SIZE - MAX_UNIT_WORDS) * 4;

template <typename T>
void StoreRelaxed(T& target, T value) {
#if defined(__cpp_lib_atomic_ref)
    std::atomic_ref<T>(target).store(value, std::memory_order_relaxed);
#else
    __atomic_store_n(&target, value, __ATOMIC_RELAXED);
#endif
}

}

u64 MergeChangedWords(std::span<u8> guest, std::span<const u8> snapshot,
                      std::span<const u8> result) {
    ASSERT(guest.size() == snapshot.size() && guest.size() == result.size());
    const size_t size = guest.size();
    u8* const out = guest.data();
    const u8* const before = snapshot.data();
    const u8* const after = result.data();
    u64 written = 0;
    const auto merge_byte = [&](size_t i) {
        if (before[i] != after[i]) {
            StoreRelaxed(out[i], after[i]);
            ++written;
        }
    };
    const size_t head =
        (std::min)(size, static_cast<size_t>((4 - (reinterpret_cast<uintptr_t>(out) & 3)) & 3));
    size_t i = 0;
    for (; i < head; ++i) {
        merge_byte(i);
    }
    const size_t words_end = head + (size - head) / 4 * 4;
    for (; i < words_end; i += 4) {
        u32 old_word;
        u32 new_word;
        std::memcpy(&old_word, before + i, sizeof(u32));
        std::memcpy(&new_word, after + i, sizeof(u32));
        if (old_word != new_word) {
            StoreRelaxed(*reinterpret_cast<u32*>(out + i), new_word);
            written += sizeof(u32);
        }
    }
    for (; i < size; ++i) {
        merge_byte(i);
    }
    return written;
}

bool WriteBackMerge::Supported(const Device& device) {
    return device.IsKhrPushDescriptorSupported() && device.MaxPushDescriptors() >= 4;
}

bool WriteBackMerge::SupportsSubgroup(const Device& device) {
    return device.GetDefaultSubgroupSize() >= MAX_UNIT_WORDS &&
           (device.GetSubgroupSupportedStages() & VK_SHADER_STAGE_COMPUTE_BIT) != 0 &&
           device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_BASIC_BIT) &&
           device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_BALLOT_BIT) &&
           device.IsSubgroupFeatureSupported(VK_SUBGROUP_FEATURE_VOTE_BIT);
}

WriteBackMerge::WriteBackMerge() = default;
WriteBackMerge::~WriteBackMerge() = default;

bool WriteBackMerge::Init(const Device& device, Kernel kernel) {
    if (pipeline) {
        return true;
    }
    if (!Supported(device)) {
        LOG_WARNING(Render_Vulkan, "[nvn] write-back merge unavailable: the device has no push "
                                   "descriptors for three storage buffers");
        return false;
    }
    const bool use_subgroup = kernel != Kernel::Workgroup && SupportsSubgroup(device);
    if (kernel == Kernel::Subgroup && !use_subgroup) {
        return false;
    }
    alignment = (std::max)(device.GetStorageBufferAlignment(), VkDeviceSize{4});
    const u64 max_range = device.GetMaxStorageBufferRange();
    if (max_range <= alignment + 4) {
        LOG_WARNING(Render_Vulkan, "[nvn] write-back merge unavailable: storage buffer range {}",
                    max_range);
        return false;
    }
    part_bytes = (std::min)(MAX_PART_BYTES, (max_range - alignment) & ~u64{3});
    try {
        const vk::Device& logical = device.GetLogical();
        std::array<VkDescriptorSetLayoutBinding, 4> bindings{};
        for (u32 i = 0; i < bindings.size(); ++i) {
            bindings[i] = {
                .binding = i,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .descriptorCount = 1,
                .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
                .pImmutableSamplers = nullptr,
            };
        }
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
        const auto create_pipeline = [&](std::span<const u32> code) {
            const vk::ShaderModule module = logical.CreateShaderModule({
                .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                .pNext = nullptr,
                .flags = 0,
                .codeSize = code.size_bytes(),
                .pCode = code.data(),
            });
            return logical.CreateComputePipeline(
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
                VK_NULL_HANDLE);
        };
        if (use_subgroup) {
            try {
                pipeline = create_pipeline(NVN_WB_MERGE_SUBGROUP_COMP_SPV);
            } catch (const vk::Exception& exception) {
                if (kernel == Kernel::Subgroup || exception.GetResult() == VK_ERROR_DEVICE_LOST) {
                    throw;
                }
                LOG_WARNING(Render_Vulkan, "[nvn] subgroup write-back merge unavailable: {}",
                            exception.what());
            }
        }
        if (!pipeline) {
            pipeline = create_pipeline(NVN_WB_MERGE_COMP_SPV);
        }
    } catch (const vk::Exception& exception) {
        LOG_ERROR(Render_Vulkan, "[nvn] write-back merge pipeline failed: {}", exception.what());
        pipeline = {};
        pipeline_layout = {};
        set_layout = {};
        return false;
    }
    if (device.GetDispatchLoader().vkCmdPushDescriptorSetWithTemplateKHR) {
        std::array<VkDescriptorUpdateTemplateEntry, 4> entries{};
        for (u32 i = 0; i < entries.size(); ++i) {
            entries[i] = {
                .dstBinding = i,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .offset = i * sizeof(VkDescriptorBufferInfo),
                .stride = sizeof(VkDescriptorBufferInfo),
            };
        }
        try {
            update_template = device.GetLogical().CreateDescriptorUpdateTemplate({
                .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO,
                .descriptorUpdateEntryCount = static_cast<u32>(entries.size()),
                .pDescriptorUpdateEntries = entries.data(),
                .templateType = VK_DESCRIPTOR_UPDATE_TEMPLATE_TYPE_PUSH_DESCRIPTORS_KHR,
                .descriptorSetLayout = *set_layout,
                .pipelineBindPoint = VK_PIPELINE_BIND_POINT_COMPUTE,
                .pipelineLayout = *pipeline_layout,
                .set = 0,
            });
        } catch (const vk::Exception& exception) {
            if (exception.GetResult() == VK_ERROR_DEVICE_LOST) {
                throw;
            }
            LOG_WARNING(Render_Vulkan, "[nvn] Using individual write-back descriptors: {}",
                        exception.what());
        }
    }
    return true;
}

u64 WriteBackMerge::Record(vk::CommandBuffer cmd, std::span<const MergeRange> ranges) const {
    ASSERT(pipeline);
    u64 recorded = 0;
    bool bound = false;
    for (const MergeRange& range : ranges) {
        if (range.size == 0) {
            continue;
        }
        if (((range.result_off ^ range.guest_off) & 3) != 0 ||
            ((range.snapshot_off ^ range.guest_off) & 3) != 0) {
            LOG_ERROR(Render_Vulkan,
                      "[nvn] write-back merge: offsets result {:#x} snapshot {:#x} guest {:#x} "
                      "differ modulo 4, {} bytes not merged",
                      range.result_off, range.snapshot_off, range.guest_off, range.size);
            continue;
        }
        if (!bound) {
            cmd.BindPipeline(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline);
            bound = true;
        }
        u64 begin = 0;
        while (begin < range.size) {
            const u64 limit = ((range.guest_off + begin) & ~u64{3}) + part_bytes;
            const u64 end = (std::min)(range.size, limit - range.guest_off);
            RecordPart(cmd, range, begin, end);
            begin = end;
        }
        ++recorded;
    }
    return recorded;
}

void WriteBackMerge::RecordPart(vk::CommandBuffer cmd, const MergeRange& range, u64 begin,
                                u64 end) const {
    struct Binding {
        VkDescriptorBufferInfo info;
        u32 word;
    };
    const auto bind = [&](VkBuffer buffer, u64 offset) {
        const u64 first = (offset + begin) & ~u64{3};
        const u64 last = (offset + end + 3) & ~u64{3};
        const u64 base = first / alignment * alignment;
        return Binding{{.buffer = buffer, .offset = base, .range = last - base},
                       static_cast<u32>((first - base) / 4)};
    };
    const std::array<Binding, 4> bindings{
        bind(range.result, range.result_off),
        bind(range.snapshot, range.snapshot_off),
        bind(range.guest, range.guest_off),
        stats != VK_NULL_HANDLE
            ? Binding{{.buffer = stats, .offset = 0, .range = VK_WHOLE_SIZE}, 0}
            : bind(range.guest, range.guest_off),
    };
    const u64 guest_begin = range.guest_off + begin;
    const u64 guest_end = range.guest_off + end;
    const u32 words = static_cast<u32>((((guest_end + 3) & ~u64{3}) - (guest_begin & ~u64{3})) / 4);
    const u32 head_shift = static_cast<u32>(guest_begin & 3) * 8;
    const u32 tail_bytes = static_cast<u32>(guest_end & 3);
    const bool lines = line_mode && range.lines;
    const bool counted = stats != VK_NULL_HANDLE && range.stat_slot != 0xFFFFFFFFu;
    const u32 line_phase =
        counted || lines
            ? static_cast<u32>((bindings[2].info.offset / 4 + bindings[2].word) % unit_words)
            : 0;
    const PushConstants constants{
        .result_word = bindings[0].word,
        .snapshot_word = bindings[1].word,
        .guest_word = bindings[2].word,
        .words = words,
        .head_mask = ~u32{0} << head_shift,
        .tail_mask = tail_bytes == 0 ? ~u32{0} : (u32{1} << (tail_bytes * 8)) - 1,
        .stat_slot = stats != VK_NULL_HANDLE ? range.stat_slot : u32{0xFFFFFFFFu},
        .line_phase = line_phase,
        .flags = counted || lines ? (lines ? FLAG_LINES : 0) |
                                        (static_cast<u32>(std::countr_zero(unit_words)) << 8)
                                  : 0,
    };
    if (update_template) {
        const std::array infos{bindings[0].info, bindings[1].info, bindings[2].info, bindings[3].info};
        CommandStream::PushTemplate(cmd, *update_template, *pipeline_layout, 0,
                                    std::as_bytes(std::span{infos}));
    } else {
        std::array<VkWriteDescriptorSet, 4> writes{};
        for (u32 i = 0; i < writes.size(); ++i) {
            writes[i] = {
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .pNext = nullptr,
                .dstSet = VK_NULL_HANDLE,
                .dstBinding = i,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                .pImageInfo = nullptr,
                .pBufferInfo = &bindings[i].info,
                .pTexelBufferView = nullptr,
            };
        }
        cmd.PushDescriptorSetKHR(VK_PIPELINE_BIND_POINT_COMPUTE, *pipeline_layout, 0, writes);
    }
    cmd.PushConstants(*pipeline_layout, VK_SHADER_STAGE_COMPUTE_BIT, constants);
    cmd.Dispatch((words + line_phase + GROUP_SIZE - 1) / GROUP_SIZE, 1, 1);
}

}
