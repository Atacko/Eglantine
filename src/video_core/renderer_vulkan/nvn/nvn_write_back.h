// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once


#include <span>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

u64 MergeChangedWords(std::span<u8> guest, std::span<const u8> snapshot,
                      std::span<const u8> result);

struct MergeRange {
    VkBuffer result;
    u64 result_off;
    VkBuffer snapshot;
    u64 snapshot_off;
    VkBuffer guest;
    u64 guest_off;
    u64 size;
    u32 stat_slot{0xFFFFFFFFu};
    bool lines{false};
};

class WriteBackMerge {
public:
    enum class Kernel { Auto, Workgroup, Subgroup };

    [[nodiscard]] static bool Supported(const Device& device);
    [[nodiscard]] static bool SupportsSubgroup(const Device& device);

    WriteBackMerge();
    ~WriteBackMerge();
    WriteBackMerge(const WriteBackMerge&) = delete;
    WriteBackMerge& operator=(const WriteBackMerge&) = delete;

    bool Init(const Device& device, Kernel kernel = Kernel::Auto);
    void SetStats(VkBuffer buffer) noexcept {
        stats = buffer;
    }
    void SetLineMode(bool enabled, u32 words_per_unit = 8) noexcept {
        line_mode = enabled;
        unit_words = words_per_unit >= 32 ? 32 : 8;
    }
    [[nodiscard]] u32 UnitWords() const noexcept {
        return unit_words;
    }
    [[nodiscard]] bool Ready() const noexcept {
        return static_cast<bool>(pipeline);
    }

    u64 Record(vk::CommandBuffer cmd, std::span<const MergeRange> ranges) const;

private:
    void RecordPart(vk::CommandBuffer cmd, const MergeRange& range, u64 begin, u64 end) const;

    vk::DescriptorSetLayout set_layout;
    vk::PipelineLayout pipeline_layout;
    vk::DescriptorUpdateTemplate update_template;
    vk::Pipeline pipeline;
    u64 alignment{};
    u64 part_bytes{};
    VkBuffer stats{VK_NULL_HANDLE};
    bool line_mode{false};
    u32 unit_words{8};
};

}
