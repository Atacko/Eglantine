// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Streamline {

struct DlssFiles {
    std::filesystem::path folder;
    std::filesystem::path interposer;
    std::filesystem::path model;
    std::filesystem::path app_model;
    std::string interposer_version;
    std::string model_version;
    std::string app_model_version;
};

[[nodiscard]] DlssFiles FindDlssFiles();

[[nodiscard]] std::filesystem::path UserFolder();

[[nodiscard]] bool IsStreamlineModule(const std::filesystem::path& path);

[[nodiscard]] bool IsSignedByNvidia(const std::filesystem::path& path);

bool Start();

[[nodiscard]] bool WantsDevice();

[[nodiscard]] std::vector<std::string> InstanceExtensions();
[[nodiscard]] std::vector<std::string> DeviceExtensions();

bool AttachDevice(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
                  u32 graphics_family, vk::DeviceDispatch& dld);

[[nodiscard]] bool IsDlssAvailable();

void Stop();

}
