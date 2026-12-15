// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#pragma once

#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <vector>

#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn {

// The update template reads the same type-grouped order that replay uses for its scratch arrays.
struct DescriptorTemplateLayout {
    enum Section : size_t { Buffers, Images, Views, Count };
    static constexpr std::array Strides{
        sizeof(VkDescriptorBufferInfo), sizeof(VkDescriptorImageInfo), sizeof(VkBufferView)};

    static Section SectionOf(VkDescriptorType type) {
        switch (type) {
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            return Buffers;
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            return Images;
        case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
            return Views;
        default:
            return Count;
        }
    }

    [[nodiscard]] std::array<size_t, Count> Offsets() const {
        static_assert(Strides[Buffers] % alignof(VkDescriptorImageInfo) == 0);
        static_assert(Strides[Buffers] % alignof(VkBufferView) == 0);
        static_assert(Strides[Images] % alignof(VkBufferView) == 0);
        const size_t buffer_bytes = counts[Buffers] * Strides[Buffers];
        return {0, buffer_bytes, buffer_bytes + counts[Images] * Strides[Images]};
    }

    [[nodiscard]] static VkDescriptorUpdateTemplateEntry Entry(
        const VkDescriptorSetLayoutBinding& binding, std::array<size_t, Count>& offsets) {
        const auto section = SectionOf(binding.descriptorType);
        const size_t stride = Strides[section];
        const size_t offset = offsets[section];
        offsets[section] += binding.descriptorCount * stride;
        return {
            .dstBinding = binding.binding,
            .dstArrayElement = 0,
            .descriptorCount = binding.descriptorCount,
            .descriptorType = binding.descriptorType,
            .offset = offset,
            .stride = stride,
        };
    }

    [[nodiscard]] const void* Pack(std::span<const VkDescriptorBufferInfo> buffers,
                                   std::span<const VkDescriptorImageInfo> images,
                                   std::span<const VkBufferView> views,
                                   std::vector<std::byte>& scratch) const {
        if (counts != std::array{buffers.size(), images.size(), views.size()}) {
            return nullptr;
        }
        if (images.empty() && views.empty()) {
            return buffers.data();
        }
        if (buffers.empty() && views.empty()) {
            return images.data();
        }
        if (buffers.empty() && images.empty()) {
            return views.data();
        }
        const auto offsets = Offsets();
        const size_t size = offsets[Views] + views.size_bytes();
        if (scratch.size() < size) {
            scratch.resize(size);
        }
        const auto copy = [&](Section section, auto values) {
            if (!values.empty()) {
                std::memcpy(scratch.data() + offsets[section], values.data(), values.size_bytes());
            }
        };
        copy(Buffers, buffers);
        copy(Images, images);
        copy(Views, views);
        return scratch.data();
    }

    std::array<size_t, Count> counts{};
};

} // namespace Vulkan::Nvn
