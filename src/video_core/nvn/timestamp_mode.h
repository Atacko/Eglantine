// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <functional>
#include <optional>
#include <string_view>

#include "common/common_types.h"
#include "common/settings_enums.h"
#include "video_core/gpu_timestamp.h"

namespace VideoCommon::Nvn {

enum class TimestampMode : u8 {
    Legacy,
    Real,
};

inline constexpr TimestampMode DefaultTimestampMode = TimestampMode::Real;

class FrameReportClock {
public:
    [[nodiscard]] u64 Map(u64 guest_ns, Settings::GpuClock clock) {
        if (clock == Settings::GpuClock::Normal) {
            return guest_ns;
        }
        if (!origin) {
            origin = guest_ns;
        }
        const u64 elapsed = (std::max)(guest_ns, *origin) - *origin;
        last = (std::max)(last, *origin + elapsed / Tegra::AmpereClockDivisor(clock));
        return last;
    }

    void EndFrame() {
        origin.reset();
    }

private:
    std::optional<u64> origin;
    u64 last{};
};

[[nodiscard]] std::optional<TimestampMode> ParseTimestampMode(std::string_view text);

[[nodiscard]] TimestampMode TimestampModeFromValue(const char* value, bool& valid);

[[nodiscard]] TimestampMode CurrentTimestampMode();

void SetTimestampModeOverride(std::optional<TimestampMode> mode);

[[nodiscard]] constexpr u64 GpuTicksToNanoseconds(u64 ticks) {
    return ticks / 384 * 625 + ticks % 384 * 625 / 384;
}
[[nodiscard]] constexpr u64 NanosecondsToGpuTicks(u64 nanoseconds) {
    return nanoseconds / 625 * 384 + nanoseconds % 625 * 384 / 625;
}

[[nodiscard]] constexpr u64 GpuClockDivisor(Settings::GpuClock clock, bool switch2_title) {
    if (switch2_title) {
        return 1;
    }
    switch (clock) {
    case Settings::GpuClock::Boost:
        return 256;
    case Settings::GpuClock::Overclock:
        return 512;
    default:
        return 1;
    }
}

[[nodiscard]] u64 CurrentGpuClockDivisor();

[[nodiscard]] constexpr u64 ReportFieldToNanoseconds(bool switch2_title, u64 field) {
    return switch2_title ? field : GpuTicksToNanoseconds(field);
}

template <typename GuestNs, typename DividedTicks>
[[nodiscard]] u64 EmulatedReportField(bool switch2_title, GuestNs&& guest_ns,
                                      DividedTicks&& divided_gpu_ticks) {
    return switch2_title ? static_cast<u64>(guest_ns()) : static_cast<u64>(divided_gpu_ticks());
}

[[nodiscard]] u64 GuestNanosecondsToReportField(u64 guest_ns);

void SetGuestClockSource(std::function<u64()> source);

[[nodiscard]] u64 GuestClockNanoseconds();

void SetLegacyTickSource(std::function<u64()> source);

[[nodiscard]] u64 LegacyReportTicks();

[[nodiscard]] u64 LegacyReportField();

class GpuClockMap {
public:
    static constexpr s64 WindowNs = 4'000'000'000;

    enum class Policy : u8 {
        Window,
        Global,
    };

    explicit GpuClockMap(Policy selected = Policy::Window) : policy{selected} {}

    [[nodiscard]] s64 Map(s64 gpu_ns, s64 now_ns);

    [[nodiscard]] s64 Offset() const {
        return offset;
    }

    [[nodiscard]] static Policy PolicyFromEnvironment();

private:
    Policy policy;
    bool started{false};
    s64 bucket_start{};
    s64 current_min{};
    s64 previous_min{};
    bool has_previous{false};
    s64 offset{};
};

[[nodiscard]] bool TimestampTraceEnabled();

void TraceSamplesReport(u64 address, u64 value);

}
