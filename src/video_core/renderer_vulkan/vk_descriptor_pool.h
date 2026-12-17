// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <map>
#include <mutex>
#include <shared_mutex>
#include <span>
#include <vector>

#include "common/assert.h"
#include "shader_recompiler/shader_info.h"
#include "video_core/renderer_vulkan/vk_resource_pool.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {

class Device;
class Scheduler;

struct DescriptorBank;

struct DescriptorBankInfo {
    [[nodiscard]] bool IsSuperset(const DescriptorBankInfo& subset) const noexcept;

    u32 uniform_buffers{};
    u32 storage_buffers{};
    u32 texture_buffers{};
    u32 image_buffers{};
    u32 textures{};
    u32 images{};
    u32 sampled_images{};
    u32 samplers{};
    s32 score{};
};

class DescriptorAllocator final : public ResourcePool {
    friend class DescriptorPool;

public:
    explicit DescriptorAllocator() = default;
    ~DescriptorAllocator() override = default;

    DescriptorAllocator& operator=(DescriptorAllocator&&) noexcept = default;
    DescriptorAllocator(DescriptorAllocator&&) noexcept = default;

    DescriptorAllocator& operator=(const DescriptorAllocator&) = delete;
    DescriptorAllocator(const DescriptorAllocator&) = delete;

    VkDescriptorSet Commit();

private:
    explicit DescriptorAllocator(const Device& device_, MasterSemaphore& master_semaphore_,
                                 DescriptorBank& bank_, VkDescriptorSetLayout layout_);

    void Allocate(size_t begin, size_t end) override;

    vk::DescriptorSets AllocateDescriptors(size_t count);

    const Device* device{};
    DescriptorBank* bank{};
    VkDescriptorSetLayout layout{};

    std::vector<vk::DescriptorSets> sets;
};

class ComputePipelineLayoutCache {
public:
    struct Entry {
        vk::DescriptorSetLayout set;
        vk::PipelineLayout pipeline;
    };

    static std::vector<u32> MakeKey(bool use_push_descriptor, bool use_descriptor_buffer,
                                    bool is_compute, bool uses_mesh, bool mesh_emulation,
                                    std::span<const VkDescriptorSetLayoutBinding> bindings) {
        std::vector<u32> key{static_cast<u32>(use_push_descriptor) |
                             static_cast<u32>(use_descriptor_buffer) << 1 |
                             static_cast<u32>(is_compute) << 2 | static_cast<u32>(uses_mesh) << 3 |
                             static_cast<u32>(mesh_emulation) << 4};
        key.reserve(1 + bindings.size() * 4);
        for (const VkDescriptorSetLayoutBinding& entry : bindings) {
            ASSERT(entry.pImmutableSamplers == nullptr);
            key.insert(key.end(), {entry.binding, static_cast<u32>(entry.descriptorType),
                                   entry.descriptorCount, entry.stageFlags});
        }
        return key;
    }

    template <typename Make>
    const Entry& Get(std::vector<u32> key, Make&& make) {
        std::scoped_lock lock{mutex};
        const auto [it, fresh] = entries.try_emplace(std::move(key));
        if (fresh) {
            try {
                it->second = make();
            } catch (...) {
                entries.erase(it);
                throw;
            }
        }
        return it->second;
    }

private:
    std::mutex mutex;
    std::map<std::vector<u32>, Entry> entries;
};

class DescriptorPool {
public:
    explicit DescriptorPool(const Device& device, Scheduler& scheduler);
    ~DescriptorPool();

    DescriptorPool& operator=(const DescriptorPool&) = delete;
    DescriptorPool(const DescriptorPool&) = delete;

    DescriptorAllocator Allocator(const Device& device, Scheduler& scheduler, VkDescriptorSetLayout layout, std::span<const Shader::Info> infos);
    DescriptorAllocator Allocator(const Device& device, Scheduler& scheduler, VkDescriptorSetLayout layout, const Shader::Info& info);
    DescriptorAllocator Allocator(const Device& device, Scheduler& scheduler, VkDescriptorSetLayout layout, const DescriptorBankInfo& info);

    ComputePipelineLayoutCache& ComputeLayoutCache() noexcept {
        return layout_cache;
    }

private:
    ComputePipelineLayoutCache layout_cache;
    DescriptorBank& Bank(const Device& device, const DescriptorBankInfo& reqs);
    std::shared_mutex banks_mutex;
    std::vector<DescriptorBankInfo> bank_infos;
    std::vector<std::unique_ptr<DescriptorBank>> banks;
};

}
