// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-3.0-or-later

#include <catch2/catch_test_macros.hpp>

#include "common/game_ids.h"
#include "core/hle/service/nx2_movie_pacing.h"

TEST_CASE("MKW movie pacing is limited to recent large frames in the current session", "[nx2]") {
    using Service::MkwMovieActivity;
    using namespace std::chrono_literals;
    CHECK(MkwMovieActivity::IsLargeMovie(Common::GameIds::MarioKartWorldProgramId, 2560));
    CHECK_FALSE(MkwMovieActivity::IsLargeMovie(Common::GameIds::MarioKartWorldProgramId, 640));
    CHECK_FALSE(MkwMovieActivity::IsLargeMovie(0x0400123400000000ULL, 2560));

    MkwMovieActivity activity;
    MkwMovieActivity other_session;
    const MkwMovieActivity::Clock::time_point start{1s};
    CHECK_FALSE(activity.Active(start));
    activity.RecordFrame(start);
    CHECK(activity.Active(start));
    CHECK(activity.Active(start + 249ms));
    CHECK_FALSE(activity.Active(start + 250ms));
    CHECK_FALSE(activity.Active(start - 1ms));
    CHECK_FALSE(other_session.Active(start));
    activity.RecordFrame(start + 200ms);
    CHECK(activity.Active(start + 300ms));
    activity.Reset();
    CHECK_FALSE(activity.Active(start + 300ms));
}

TEST_CASE("MKW full-screen movies keep their own clock at high refresh rates", "[nx2]") {
    using Service::MkwMovieActivity;
    using namespace std::chrono_literals;
    MkwMovieActivity activity;
    const MkwMovieActivity::Clock::time_point start{1s};
    CHECK(activity.PresentationSpeed(start, 275) == 275);
    CHECK(activity.PresentationSpeed(start, 0) == 0);
    activity.RecordFrame(start);
    CHECK(activity.PresentationSpeed(start, 275) == 100);
    CHECK(activity.PresentationSpeed(start, 0) == 100);
    CHECK(activity.PresentationSpeed(start, 100) == 100);
    CHECK(activity.PresentationSpeed(start, 50) == 50);
    CHECK(activity.PresentationSpeed(start + 250ms, 275) == 275);
    activity.Reset();
    CHECK(activity.PresentationSpeed(start + 100ms, 275) == 275);
}
