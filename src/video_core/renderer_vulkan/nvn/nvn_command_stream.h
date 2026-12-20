// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <memory>
#include <span>

#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn {

class CommandStream {
public:
    explicit CommandStream(const vk::DeviceDispatch& direct);
    ~CommandStream();
    CommandStream(const CommandStream&) = delete;
    CommandStream& operator=(const CommandStream&) = delete;

    [[nodiscard]] static const vk::DeviceDispatch& Dispatch(const vk::DeviceDispatch& direct);
    static void Drain();

    [[nodiscard]] static bool QueueTemplate(const vk::DeviceDispatch& direct, VkCommandBuffer cmd,
                                            VkDescriptorUpdateTemplate update_template,
                                            VkPipelineLayout layout,
                                            std::span<const VkDescriptorBufferInfo> buffers,
                                            std::span<const VkDescriptorImageInfo> images,
                                            std::span<const VkBufferView> views);
    static void PushTemplate(vk::CommandBuffer cmd, VkDescriptorUpdateTemplate update_template,
                             VkPipelineLayout layout, u32 set, std::span<const std::byte> data);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
