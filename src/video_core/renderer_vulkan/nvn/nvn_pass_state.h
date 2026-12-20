// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <array>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <type_traits>
#include <vector>

#include "video_core/vulkan_common/vulkan.h"

#include "common/common_types.h"

namespace Vulkan::Nvn {

template <typename T>
[[nodiscard]] bool ReplaceDynamicState(T& current, const T& value, bool elide) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (elide && std::memcmp(&current, &value, sizeof(T)) == 0) {
        return false;
    }
    std::memcpy(&current, &value, sizeof(T));
    return true;
}

struct SubresourceSpan {
    u32 level{0};
    u32 levels{0};
    u32 layer{0};
    u32 layers{0};
    [[nodiscard]] constexpr bool Covers(const SubresourceSpan& other) const noexcept {
        return other.level >= level && other.level + other.levels <= level + levels &&
               other.layer >= layer && other.layer + other.layers <= layer + layers;
    }
};

struct FeedbackEpoch {
    u64 value{1};
    void OnTargetChange() noexcept {
        ++value;
    }
    void OnBarrier() noexcept {
        ++value;
    }
    void OnPassEnd(bool feedback_break) noexcept {
        if (!feedback_break) {
            ++value;
        }
    }
};

template <typename Source>
struct FeedbackSnapshot {
    std::weak_ptr<Source> from;
    const void* by{nullptr};
    u64 epoch{0};
    SubresourceSpan span;

    void Record(const std::shared_ptr<Source>& source, const void* context, u64 now,
                const SubresourceSpan& copied) {
        from = source;
        by = context;
        epoch = now;
        span = copied;
    }
    [[nodiscard]] bool Serves(const std::shared_ptr<Source>& source, const void* context, u64 now,
                              const SubresourceSpan& wanted) const {
        return by == context && epoch == now && !from.owner_before(source) &&
               !source.owner_before(from) && span.Covers(wanted);
    }
};

struct PassPushWords {
    std::array<u32, 6> words{};
    float down_factor{1.0f};
    bool operator==(const PassPushWords&) const = default;
};

class PassBoundState {
public:
    static constexpr u32 MAX_STREAMS = 32;

    struct WriteSig {
        u32 binding;
        u32 type;
        u32 count;
        bool operator==(const WriteSig&) const = default;
    };
    struct ImageSig {
        VkSampler sampler;
        VkImageView view;
        VkImageLayout layout;
        bool operator==(const ImageSig&) const = default;
    };

    void Reset() noexcept {
        layout_ = VK_NULL_HANDLE;
        constants_ = false;
        area_ = false;
        descriptors_ = false;
        template_descriptors_ = false;
        bindless_set_ = VK_NULL_HANDLE;
        streams_valid_ = 0;
        index_valid_ = false;
    }

    void OnPipelineBind(VkPipelineLayout layout, bool uses_push_constants) noexcept {
        if (layout == layout_) {
            return;
        }
        layout_ = layout;
        descriptors_ = false;
        template_descriptors_ = false;
        bindless_set_ = VK_NULL_HANDLE;
        if (!uses_push_constants) {
            constants_ = false;
            area_ = false;
        }
    }

    using PushWords = PassPushWords;

    [[nodiscard]] bool TakePushConstants(bool needs_area, const PushWords& pushed = {}) noexcept {
        if (constants_ && (!needs_area || area_) && pushed == words_) {
            return true;
        }
        constants_ = true;
        area_ = area_ || needs_area;
        words_ = pushed;
        return false;
    }

    [[nodiscard]] bool TakeDescriptors(VkPipelineLayout layout, const std::vector<WriteSig>& writes,
                                       const std::vector<VkDescriptorBufferInfo>& buffers,
                                       const std::vector<ImageSig>& images) {
        if (descriptors_ && layout == layout_ && writes == writes_ && SameBuffers(buffers) &&
            images == images_) {
            return true;
        }
        writes_ = writes;
        buffers_ = buffers;
        images_ = images;
        descriptors_ = layout == layout_;
        template_descriptors_ = false;
        return false;
    }
    [[nodiscard]] bool TakeTemplateDescriptors(VkPipelineLayout layout,
                                               std::span<const VkDescriptorBufferInfo> buffers,
                                               std::span<const VkDescriptorImageInfo> images) {
        if (template_descriptors_ && layout == layout_ && SameBuffers(buffers) &&
            SameImages(images)) {
            return true;
        }
        buffers_.assign(buffers.begin(), buffers.end());
        raw_images_.assign(images.begin(), images.end());
        template_descriptors_ = layout == layout_;
        descriptors_ = false;
        return false;
    }
    void ForgetDescriptors() noexcept {
        descriptors_ = false;
        template_descriptors_ = false;
    }

    [[nodiscard]] bool TakeBindlessSet(VkPipelineLayout layout, VkDescriptorSet set) noexcept {
        if (layout == layout_ && set != VK_NULL_HANDLE && bindless_set_ == set) {
            return true;
        }
        bindless_set_ = layout == layout_ ? set : VK_NULL_HANDLE;
        return false;
    }
    void ForgetBindlessSet() noexcept {
        bindless_set_ = VK_NULL_HANDLE;
    }

    [[nodiscard]] bool TakeStream(u32 stream, VkBuffer buffer, VkDeviceSize offset) noexcept {
        if (stream >= MAX_STREAMS) {
            return false;
        }
        const u32 bit = 1u << stream;
        if ((streams_valid_ & bit) != 0 && stream_buffers_[stream] == buffer &&
            stream_offsets_[stream] == offset) {
            return true;
        }
        streams_valid_ |= bit;
        stream_buffers_[stream] = buffer;
        stream_offsets_[stream] = offset;
        return false;
    }

    [[nodiscard]] bool TakeIndexBuffer(VkBuffer buffer, VkDeviceSize offset,
                                       VkIndexType type) noexcept {
        if (index_valid_ && index_buffer_ == buffer && index_offset_ == offset &&
            index_type_ == type) {
            return true;
        }
        index_valid_ = true;
        index_buffer_ = buffer;
        index_offset_ = offset;
        index_type_ = type;
        return false;
    }
    void ForgetIndexBuffer() noexcept {
        index_valid_ = false;
    }

private:
    [[nodiscard]] bool SameBuffers(std::span<const VkDescriptorBufferInfo> other) const {
        return other.size() == buffers_.size() &&
               (other.empty() || std::memcmp(other.data(), buffers_.data(),
                                             other.size() * sizeof(VkDescriptorBufferInfo)) == 0);
    }
    [[nodiscard]] bool SameImages(std::span<const VkDescriptorImageInfo> other) const {
        if (other.size() != raw_images_.size()) {
            return false;
        }
        for (size_t i = 0; i < other.size(); ++i) {
            if (other[i].sampler != raw_images_[i].sampler ||
                other[i].imageView != raw_images_[i].imageView ||
                other[i].imageLayout != raw_images_[i].imageLayout) {
                return false;
            }
        }
        return true;
    }

    VkPipelineLayout layout_{VK_NULL_HANDLE};
    bool constants_{false};
    bool area_{false};
    PushWords words_{};
    bool descriptors_{false};
    bool template_descriptors_{false};
    VkDescriptorSet bindless_set_{VK_NULL_HANDLE};
    std::vector<WriteSig> writes_;
    std::vector<VkDescriptorBufferInfo> buffers_;
    std::vector<ImageSig> images_;
    std::vector<VkDescriptorImageInfo> raw_images_;
    u32 streams_valid_{0};
    std::array<VkBuffer, MAX_STREAMS> stream_buffers_{};
    std::array<VkDeviceSize, MAX_STREAMS> stream_offsets_{};
    bool index_valid_{false};
    VkBuffer index_buffer_{VK_NULL_HANDLE};
    VkDeviceSize index_offset_{0};
    VkIndexType index_type_{VK_INDEX_TYPE_UINT16};
};

[[nodiscard]] constexpr bool IsFlipTargetLayout(VkImageLayout layout) {
    return layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ||
           layout == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
}

template <typename T>
class FlipTargetList {
public:
    static constexpr size_t CAPACITY = 256;
    struct Entry {
        std::weak_ptr<T> target;
        VkImageLayout sampled_layout;
        u64 used;
        std::shared_ptr<const VkImageLayout> hint;

        [[nodiscard]] bool MayNeedFlip() const {
            return !hint || IsFlipTargetLayout(*hint);
        }
    };

    bool Note(const std::shared_ptr<T>& target, VkImageLayout layout,
              const std::shared_ptr<const VkImageLayout>& hint = {}) {
        ++clock;
        for (Entry& entry : entries) {
            if (!entry.target.owner_before(target) && !target.owner_before(entry.target)) {
                entry.sampled_layout = layout;
                entry.hint = hint;
                entry.used = clock;
                return false;
            }
        }
        if (entries.size() < CAPACITY) {
            entries.push_back({target, layout, clock, hint});
            return false;
        }
        Entry* oldest = &entries.front();
        for (Entry& entry : entries) {
            oldest = entry.used < oldest->used ? &entry : oldest;
        }
        *oldest = {target, layout, clock, hint};
        return true;
    }
    void Touch(size_t index) {
        entries[index].used = ++clock;
    }
    void Erase(size_t index) {
        entries[index] = std::move(entries.back());
        entries.pop_back();
    }
    [[nodiscard]] size_t Size() const noexcept {
        return entries.size();
    }
    [[nodiscard]] Entry& operator[](size_t index) {
        return entries[index];
    }

private:
    std::vector<Entry> entries;
    u64 clock{0};
};

}
