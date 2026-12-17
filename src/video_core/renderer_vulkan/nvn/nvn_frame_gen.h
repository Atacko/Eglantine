// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "video_core/vulkan_common/vulkan.h"

#include "common/common_types.h"
#include "common/settings_enums.h"
#include "video_core/renderer_vulkan/nvn/nvn_features.h"
#include "video_core/vulkan_common/vulkan_wrapper.h"

namespace Vulkan {
class Device;
class MemoryAllocator;
class PassRecorder;
struct Frame;
}

namespace Vulkan::Nvn {

enum class PresentFrameGenAction {
    Off,
    Dlss,
    Interpolate,
    NotApplied,
};

[[nodiscard]] constexpr PresentFrameGenAction ClassifyPresentFrameGen(
    bool frame_gen_enabled, Settings::FrameGenType type) {
    if (!frame_gen_enabled) {
        return PresentFrameGenAction::Off;
    }
    if (!FrameGenTypeSupported(type)) {
        return PresentFrameGenAction::NotApplied;
    }
    return PresentFrameGenAction::Interpolate;
}

[[nodiscard]] constexpr const char* FrameGenTypeName(Settings::FrameGenType type) {
    switch (type) {
    case Settings::FrameGenType::Lsfg:
        return "Lsfg";
    case Settings::FrameGenType::Fsr3:
        return "Fsr3";
    }
    return "unknown";
}

class NotAppliedWarning {
public:
    [[nodiscard]] bool ShouldWarn(Settings::FrameGenType type) {
        if (warned == type) {
            return false;
        }
        warned = type;
        return true;
    }

private:
    std::optional<Settings::FrameGenType> warned;
};

struct PresentRecording {
    vk::CommandBuffer cmdbuf;
    u64 seq{};
    std::function<bool(u64)> is_complete;
    std::vector<std::shared_ptr<void>>* keepalive{};
};

class PresentFrameGen {
public:
    PresentFrameGen();
    ~PresentFrameGen();

    void Attach(MemoryAllocator& replay_allocator, PassRecorder& recorder);

    size_t Process(const Device& device, Frame& frame, VkFormat swapchain_format,
                   VkExtent2D guest_extent, bool present_thread, const PresentRecording& recording,
                   size_t max_extra_frames);

    void GenerateInto(const Device& device, Frame& destination, size_t generation);

    void RenderSubmitStart() {}
    void RenderSubmitEnd() {}

private:
    NotAppliedWarning not_applied_warning;
};

}
