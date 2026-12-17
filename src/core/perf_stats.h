// SPDX-FileCopyrightText: 2017 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>
#include "common/common_types.h"

namespace Core {

struct PerfStatsResults {
    double system_fps;
    double average_game_fps;
    double frametime;
    double emulation_speed;
};

class PerfStats {
public:
    explicit PerfStats(u64 title_id_);
    ~PerfStats();

    using Clock = std::chrono::steady_clock;

    void BeginSystemFrame();
    void EndSystemFrame();
    void EndGameFrame();

    PerfStatsResults GetAndResetStats(std::chrono::microseconds current_system_time_us);

    double GetMeanFrametime() const;

    double GetLastFrameTimeScale() const;

    std::vector<double> GetRecentFrameTimes(Clock::duration span) const;

    static constexpr std::size_t RecentFrameCount = 4096;

private:
    mutable std::mutex object_mutex;

    u64 title_id{0};
    std::size_t current_index{0};
    std::array<double, 216000> perf_history{};

    Clock::time_point reset_point = Clock::now();
    std::chrono::microseconds reset_point_system_us{0};

    Clock::duration accumulated_frametime = Clock::duration::zero();
    u32 system_frames = 0;
    std::atomic<u32> game_frames = 0;

    Clock::time_point previous_frame_end = reset_point;
    Clock::time_point frame_begin = reset_point;
    Clock::duration previous_frame_length = Clock::duration::zero();
    double previous_fps = 0;

    std::array<std::pair<Clock::time_point, double>, RecentFrameCount> recent_frames{};
    std::size_t recent_frame_count = 0;
};

class SpeedLimiter {
public:
    using Clock = std::chrono::steady_clock;

    void DoSpeedLimiting(std::chrono::microseconds current_system_time_us);

private:
    std::chrono::microseconds previous_system_time_us{0};
    Clock::time_point previous_walltime = Clock::now();

    std::chrono::microseconds speed_limiting_delta_err{0};
};

}
