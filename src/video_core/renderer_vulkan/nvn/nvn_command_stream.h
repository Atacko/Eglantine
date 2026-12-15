// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <memory>
#include <span>

#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn {

/// One producer on the replay thread, one worker for Vulkan command recording. The worker
/// never allocates, submits or recycles command buffers. Drain before accessing the pool or
/// handing a raw command buffer to another recorder.
class CommandStream {
public:
    explicit CommandStream(const vk::DeviceDispatch& direct);
    ~CommandStream();
    CommandStream(const CommandStream&) = delete;
    CommandStream& operator=(const CommandStream&) = delete;

    [[nodiscard]] static const vk::DeviceDispatch& Dispatch(const vk::DeviceDispatch& direct);
    static void Drain();

    /// Vulkan takes an untyped pointer for this command. Only the descriptor builder knows
    /// how many bytes to retain until the worker consumes them.
    static void PushTemplate(vk::CommandBuffer cmd, VkDescriptorUpdateTemplate update_template,
                             VkPipelineLayout layout, u32 set, std::span<const std::byte> data);

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

} // namespace Vulkan::Nvn
