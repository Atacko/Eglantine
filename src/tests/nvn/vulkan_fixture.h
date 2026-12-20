// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <mutex>
#include <optional>

#include "common/dynamic_library.h"
#include "common/settings.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace NvnTest {

struct HeadlessVulkanOptions {
    std::optional<bool> nvn_hle;
    std::optional<Settings::GraphicsPath> graphics_path;
    std::optional<bool> nvn_pipeline_library;
};

struct HeadlessVulkanState;

struct HeadlessVulkan {
    std::shared_ptr<Common::DynamicLibrary> library;
    std::unique_ptr<Vulkan::vk::InstanceDispatch> dld;
    Vulkan::vk::Instance instance;
    std::unique_ptr<HeadlessVulkanState> state;
    std::unique_ptr<Vulkan::Device> device;
    std::mutex submit_mutex;
    ~HeadlessVulkan();
};

[[nodiscard]] std::unique_ptr<HeadlessVulkan> MakeHeadlessVulkan(
    HeadlessVulkanOptions options = {});

}
