// SPDX-FileCopyrightText: Copyright 2026 Duck912
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include "common/common_types.h"
#include "video_core/vulkan_common/vulkan.h"

namespace VideoCore::SamplerOverrides {

enum class ForcedFilter : u32 { None, Linear, Point };

struct Config {
    ForcedFilter filter{};
    u32 anisotropy{};
    bool diagnostics{};
};

[[nodiscard]] inline const Config& Get() {
    static const Config config = [] {
        Config result;
        if (const char* filter = std::getenv("EDEN_NX2_FORCE_FILTER"); filter != nullptr) {
            result.filter = (std::strcmp(filter, "point") == 0 || std::strcmp(filter, "nearest") == 0)
                                ? ForcedFilter::Point
                                : ForcedFilter::Linear;
        }
        if (const char* aniso = std::getenv("EDEN_NX2_FORCE_ANISO"); aniso != nullptr) {
            char* end = nullptr;
            const long value = std::strtol(aniso, &end, 10);
            if (end != aniso && *end == '\0' && value > 0) {
                result.anisotropy = static_cast<u32>(std::min(value, 16L));
            }
        }
        result.diagnostics = std::getenv("EDEN_NX2_SAMPLER_DIAGNOSTICS") != nullptr;
        return result;
    }();
    return config;
}

[[nodiscard]] inline bool ShouldLog() {
    if (!Get().diagnostics) {
        return false;
    }
    static std::atomic<u32> logged{};
    return logged.fetch_add(1, std::memory_order_relaxed) < 64;
}

inline bool ApplyFilters(VkFilter& mag, VkFilter& min, VkSamplerMipmapMode& mip, f32& anisotropy) {
    const Config& config = Get();
    bool forced = false;
    if (config.filter != ForcedFilter::None) {
        const bool point = config.filter == ForcedFilter::Point;
        mag = point ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        min = mag;
        mip = point ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        if (point) {
            anisotropy = 1.0f;
        }
        forced = true;
    }
    if (config.anisotropy != 0 && mag == VK_FILTER_LINEAR && min == VK_FILTER_LINEAR) {
        anisotropy = static_cast<f32>(config.anisotropy);
        forced = true;
    }
    return forced;
}

inline bool ApplyLod(f32& min_lod, f32& max_lod) {
    if (Get().filter != ForcedFilter::Linear) {
        return false;
    }
    min_lod = 0.0f;
    max_lod = VK_LOD_CLAMP_NONE;
    return true;
}

}
