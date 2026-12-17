// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "shader_recompiler/bindless_table.h"
#include "video_core/vulkan_common/vulkan_device.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan::Nvn {

[[nodiscard]] vk::DescriptorSetLayout MakeBindlessSetLayout(const Device& device);

[[nodiscard]] VkImageViewType BindlessViewType(Shader::TextureType type);

}
