// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

struct VmaAllocator_T;
using VmaAllocator = VmaAllocator_T*;

namespace Common {
class HostMemory;
}

namespace Vulkan {
class Device;
}

namespace Vulkan::Nvn {

constexpr VkBufferUsageFlags POOL_BUFFER_USAGE =
    VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
    VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
    VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
    VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;

constexpr VkBufferUsageFlags POOL_BUFFER_USAGE_ADDRESSABLE =
    POOL_BUFFER_USAGE | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

struct ImportedBuffer {
    vk::DeviceMemory memory;
    vk::Buffer buffer;
    VkDeviceSize size{};
};

struct ImportedChunk {
    vk::DeviceMemory memory;
    u8* host{};
    VkDeviceSize size{};
    u32 memory_type_bits{};
    u32 type_index{};
    u64 guest_base{};
    vk::Buffer address_buffer;
    u64 device_address{};
    Common::HostMemory* pin_memory{};
    const void* pin_host{};
    u64 pin_size{};
};

class HostImporter {
public:
    HostImporter(const Device& device, VmaAllocator allocator);

    [[nodiscard]] bool Available() const noexcept {
        return get_properties != nullptr;
    }

    [[nodiscard]] u64 Alignment() const noexcept {
        return min_alignment;
    }

    [[nodiscard]] bool IsAligned(const void* ptr, u64 size) const noexcept;

    VkResult Import(void* ptr, VkDeviceSize size, VkBufferUsageFlags usage, ImportedBuffer& out,
                    std::string& error) const;

    [[nodiscard]] bool ProbeSharedMapping(VkBufferUsageFlags usage, std::string& error,
                                          VkResult& out_result) const;

    static void MakeResident(const u8* ptr, VkDeviceSize size);

    struct ImportTiming {
        u64 resident_ns{};
        u64 props_ns{};
        u64 alloc_ns{};
    };

    VkResult ImportChunk(u8* ptr, VkDeviceSize size, VkBufferUsageFlags usage, ImportedChunk& out,
                         std::string& error, ImportTiming* timing = nullptr) const;

    VkResult CreateBufferInChunk(const ImportedChunk& chunk, VkDeviceSize offset, VkDeviceSize size,
                                 VkBufferUsageFlags usage, vk::Buffer& out,
                                 std::string& error) const;

private:
    const Device& device;
    VmaAllocator allocator;
    PFN_vkGetMemoryHostPointerPropertiesEXT get_properties{};
    u64 min_alignment{};
};

}
