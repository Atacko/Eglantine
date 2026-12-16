// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <chrono>
#include <limits>
#include <optional>

#include "common/common_types.h"
#include "common/game_ids.h"

namespace Service {

// Playback policy informed by Lichii #809, #2010 and #3134. Acquiring a picture
// isn't the same as displaying it. In particular a burst of early acquires must not
// pull the clock ahead of audio and make the next pictures look late.
class Nx2MovieClock {
public:
    void Reset() {
        anchor.reset();
        acquired_image.reset();
        interval = 0;
    }

    void Acquired(s64 now, u64 pts, u64 resume, u64 presents, u32 image, u64 duration) {
        const auto due = Due(now, resume);
        if (!due || pts < acquired_pts || (*due > pts && *due - pts > MaxLagUs)) {
            anchor = Anchor{now, pts, resume};
        }
        acquired_at = now;
        acquired_pts = pts;
        acquired_present = presents;
        acquired_image = image;
        interval = duration;
    }

    void SetInterval(u64 pts, u64 duration) {
        if (anchor && pts == acquired_pts && !interval) {
            interval = duration;
        }
    }

    // A client holding a new picture for several presents before returning the
    // older one is timing playback itself. A single-buffer client returns that
    // picture directly, so allow the normal display interval before following it.
    void Released(s64 now, u64 presents, u32 image, u64 fallback_interval) {
        if (!anchor || !acquired_image || presents < acquired_present || now < acquired_at) {
            return;
        }
        const u64 held = presents - acquired_present;
        const u64 period = interval ? interval : fallback_interval;
        const bool own = *acquired_image == image;
        if (own) {
            acquired_image.reset();
        }
        if ((!own && held >= 2) ||
            (own && held > 2 && period && static_cast<u64>(now - acquired_at) >= period * 3 / 2)) {
            anchor = Anchor{now, acquired_pts, anchor->resume};
        }
    }

    void Unregister(u32 image) {
        if (acquired_image == image) {
            acquired_image.reset();
        }
    }

    [[nodiscard]] std::optional<u64> Due(s64 now, u64 resume) const {
        if (!anchor || resume != anchor->resume || now < anchor->time || now < acquired_at ||
            now - acquired_at > PauseUs) {
            return std::nullopt;
        }
        const u64 elapsed = static_cast<u64>(now - anchor->time);
        if (elapsed > (std::numeric_limits<u64>::max)() - anchor->pts) {
            return std::nullopt;
        }
        return anchor->pts + elapsed;
    }

    [[nodiscard]] u64 LastPts() const {
        return acquired_pts;
    }

private:
    static constexpr s64 PauseUs = 1'000'000;
    static constexpr u64 MaxLagUs = 3'000'000;
    struct Anchor {
        s64 time;
        u64 pts;
        u64 resume;
    };
    std::optional<Anchor> anchor;
    std::optional<u32> acquired_image;
    s64 acquired_at{};
    u64 acquired_pts{};
    u64 acquired_present{};
    u64 interval{};
};

class MkwMovieActivity {
public:
    using Clock = std::chrono::steady_clock;

    static constexpr bool IsLargeMovie(u64 program_id, u32 width) {
        return program_id == Common::GameIds::MarioKartWorldProgramId && width >= 1920;
    }

    void RecordFrame(Clock::time_point now) {
        last_frame.store(Ticks(now), std::memory_order_relaxed);
    }

    void Reset() {
        last_frame.store(0, std::memory_order_relaxed);
    }

    bool Active(Clock::time_point now) const {
        const s64 last = last_frame.load(std::memory_order_relaxed);
        const s64 elapsed = Ticks(now) - last;
        return last != 0 && elapsed >= 0 && elapsed < 250'000'000;
    }

    /// Full-screen movies advance one image per present. Keep the 60 Hz clock
    /// during high-refresh gameplay and when the speed limit is disabled.
    u32 PresentationSpeed(Clock::time_point now, u32 speed) const {
        return Active(now) && (speed == 0 || speed > 100) ? 100 : speed;
    }

private:
    static s64 Ticks(Clock::time_point now) {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count();
    }

    std::atomic<s64> last_frame{};
};

} // namespace Service
