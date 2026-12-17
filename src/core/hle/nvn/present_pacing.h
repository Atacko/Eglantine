// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "common/common_types.h"

namespace Core::NvnHle {

[[nodiscard]] constexpr s32 AdaptivePresentInterval(s32 requested, bool mkw_adaptive,
                                                    bool video) noexcept {
    return mkw_adaptive && !video && requested == 2 ? 1 : requested;
}

struct PresentPaceInputs {
    s32 present_interval{1};
    u32 frame_rate_cap{};
    bool use_speed_limit{true};
    u32 speed_limit_percent{100};
    bool video_framerate{};
};

enum class PaceMode {
    SpeedLimiter,
    None,
    Interval,
};

struct PacePlan {
    PaceMode mode{PaceMode::None};
    std::chrono::nanoseconds interval{};
};

[[nodiscard]] constexpr PacePlan PlanPresentPacing(const PresentPaceInputs& in) noexcept {
    const bool limited = in.use_speed_limit && in.speed_limit_percent != 0;
    if (!in.video_framerate) {
        if (in.frame_rate_cap == 0) {
            return {PaceMode::SpeedLimiter, {}};
        }
        if (!limited) {
            return {PaceMode::None, {}};
        }
    }
    const s64 percent = in.video_framerate ? 100 : in.speed_limit_percent;
    const s64 swap = std::clamp<s64>(in.present_interval, 1, 4);
    s64 ns = 100'000'000'000LL * swap / 60 / percent;
    if (in.frame_rate_cap != 0) {
        ns = std::max<s64>(ns, 100'000'000'000LL / in.frame_rate_cap / percent);
    }
    return {PaceMode::Interval, std::chrono::nanoseconds{ns}};
}

[[nodiscard]] constexpr u64 ScaledDisplayPeriodNs(u64 period_ns,
                                                  const PresentPaceInputs& in) noexcept {
    if (in.video_framerate || !in.use_speed_limit || in.speed_limit_percent == 0) {
        return period_ns;
    }
    return period_ns * 100 / in.speed_limit_percent;
}

class PresentDepthLimit {
public:
    static constexpr u32 MaxDepth = 7;

    explicit constexpr PresentDepthLimit(u32 max_unfinished) noexcept
        : limit{std::min(max_unfinished, MaxDepth)} {}

    [[nodiscard]] constexpr u32 Limit() const noexcept {
        return limit;
    }

    [[nodiscard]] constexpr u64 OnPresent(u64 seq) noexcept {
        ring[count % ring.size()] = seq;
        ++count;
        if (count <= limit) {
            return 0;
        }
        return ring[(count - 1 - limit) % ring.size()];
    }

private:
    u32 limit;
    u64 count{};
    std::array<u64, MaxDepth + 1> ring{};
};

[[nodiscard]] inline std::optional<u32> ParseMaxFramesInFlight(const char* value) noexcept {
    if (value == nullptr) {
        return 1;
    }
    if (std::string_view{value} == "self") {
        return 0;
    }
    if (std::string_view{value} == "off") {
        return std::nullopt;
    }
    if (*value < '0' || *value > '9') {
        return std::nullopt;
    }
    char* end = nullptr;
    const unsigned long n = std::strtoul(value, &end, 10);
    if (*end != '\0' || n == 0) {
        return std::nullopt;
    }
    return static_cast<u32>(std::min<unsigned long>(n, PresentDepthLimit::MaxDepth));
}

}
