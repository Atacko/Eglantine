// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"
#include "video_core/vulkan_common/vma.h"

namespace Vulkan {

    class Device;

    enum class MemoryUsage {
        DeviceLocal,
        Upload,
        Download,
        Stream,
    };

    enum class AllocationKind : u8 {
        Other,
        StorageImage,
        PoolBuffer,
        Shadow,
        Mirror,
        Arena,
        Staging,
        Count,
    };

    [[nodiscard]] const char* AllocationKindName(AllocationKind kind);

    struct AllocationSpills {
        static constexpr size_t KINDS = static_cast<size_t>(AllocationKind::Count);
        std::array<std::atomic<u64>, KINDS> count{};
        std::array<std::atomic<u64>, KINDS> bytes{};
        std::atomic<u64> over_budget_count{};
        std::atomic<u64> over_budget_bytes{};
        std::atomic<u64> host_fallback_count{};
        std::atomic<u64> host_fallback_bytes{};
    };

    bool CountSpill(AllocationSpills& spills, AllocationKind kind, bool wanted_device_local,
                    VkMemoryPropertyFlags flags, u64 size);

    template<typename F>
    void ForEachDeviceLocalHostVisibleHeap(const Device &device, F &&f) {
        auto memory_props = device.GetPhysical().GetMemoryProperties().memoryProperties;
        for (size_t i = 0; i < memory_props.memoryTypeCount; i++) {
            auto &memory_type = memory_props.memoryTypes[i];
            if ((memory_type.propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) &&
                (memory_type.propertyFlags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {
                f(memory_type.heapIndex, memory_props.memoryHeaps[memory_type.heapIndex]);
            }
        }
    }

    class MemoryCommit {
    public:
        MemoryCommit() noexcept = default;

        MemoryCommit(VmaAllocator allocator, VmaAllocation allocation,
                     const VmaAllocationInfo &info) noexcept;

        ~MemoryCommit();

        MemoryCommit(const MemoryCommit &) = delete;

        MemoryCommit &operator=(const MemoryCommit &) = delete;

        MemoryCommit(MemoryCommit &&) noexcept;

        MemoryCommit &operator=(MemoryCommit &&) noexcept;

        [[nodiscard]] std::span<u8> Map();

        [[nodiscard]] std::span<const u8> Map() const;

        void Unmap();

        explicit operator bool() const noexcept { return allocation != nullptr; }

        VkDeviceMemory Memory() const noexcept { return memory; }

        VkDeviceSize Offset() const noexcept { return offset; }

        VkDeviceSize Size() const noexcept { return size; }

        VmaAllocation Allocation() const noexcept { return allocation; }

    private:
        void Release();

        VmaAllocator allocator{};
        VmaAllocation allocation{};
        VkDeviceMemory memory{};
        VkDeviceSize offset{};
        VkDeviceSize size{};
        void *mapped_ptr{};
    };

    class MemoryAllocator {
    public:
        explicit MemoryAllocator(const Device &device_);

        explicit MemoryAllocator(const Device &device_, VmaAllocator allocator_);

        ~MemoryAllocator();

        MemoryAllocator &operator=(const MemoryAllocator &) = delete;

        MemoryAllocator(const MemoryAllocator &) = delete;

        void TrackSpills(AllocationSpills* spills_, bool device_strict_) noexcept {
            spills = spills_;
            device_strict = device_strict_;
        }

        vk::Image CreateImage(const VkImageCreateInfo &ci, bool dedicated = false,
                              bool transient = false,
                              AllocationKind kind = AllocationKind::Other) const;

        vk::Image CreateImage(const VkImageCreateInfo &ci, bool dedicated,
                              AllocationKind kind, bool transient = false) const {
            return CreateImage(ci, dedicated, transient, kind);
        }

        vk::Image CreateUnbackedImage(const VkImageCreateInfo &ci, bool aliased = false) const;

        bool CreateBufferInSeparatePool(const VkBufferCreateInfo& ci, MemoryUsage usage,
                                        const VmaAllocationCreateInfo& alloc_ci, VkBuffer& handle,
                                        VmaAllocation& allocation,
                                        VmaAllocationInfo& alloc_info) const;

        VmaAllocation AllocateSparseMemory(const VkMemoryRequirements &requirements,
                                           VkDeviceMemory &memory, VkDeviceSize &offset) const;

        void FreeSparseMemory(VmaAllocation allocation) const;

        u32 MemoryPressureEvents() const noexcept {
            return pressure_events.load(std::memory_order_relaxed);
        }

        vk::Buffer CreateBuffer(const VkBufferCreateInfo &ci, MemoryUsage usage) const;

        vk::Buffer CreateBuffer(const VkBufferCreateInfo &ci, MemoryUsage usage,
                                AllocationKind kind) const;

        vk::Buffer CreateBuffer(const VkBufferCreateInfo &ci, MemoryUsage usage,
                                VkDeviceSize min_alignment) const;

        MemoryCommit Commit(const VkMemoryRequirements &requirements, MemoryUsage usage);

        MemoryCommit Commit(const vk::Buffer &buffer, MemoryUsage usage);

    private:
        bool CreateImageInSeparatePool(const VkImageCreateInfo& ci,
                                       const VmaAllocationCreateInfo& alloc_ci, VkImage& handle,
                                       VmaAllocation& allocation, VmaAllocationInfo& info) const;

        static bool IsAutoUsage(VmaMemoryUsage u) noexcept {
            switch (u) {
                case VMA_MEMORY_USAGE_AUTO:
                case VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE:
                case VMA_MEMORY_USAGE_AUTO_PREFER_HOST:
                    return true;
                default:
                    return false;
            }
        }

        const Device &device;
        VmaAllocator allocator;
        const VkPhysicalDeviceMemoryProperties properties;
        VkDeviceSize buffer_image_granularity;
        u32 valid_memory_types{~0u};
        mutable std::atomic<u32> pressure_events{0};
        AllocationSpills* spills{};
        bool device_strict{};
        mutable std::array<VmaPool, VK_MAX_MEMORY_TYPES> transient_image_pools{};
        mutable std::mutex image_pool_mutex;
        mutable std::mutex buffer_type_mutex;
        mutable std::unordered_map<u64, u32> buffer_memory_types;
    };

    void LogMemoryStatistics(const Device& device);

}
