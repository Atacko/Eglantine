// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>

#include <catch2/catch_test_macros.hpp>

#include "common/game_ids.h"
#include "core/hle/service/filesystem/fsp/fs_read_timing.h"
#include "core/hle/service/nx2_movie_pacing.h"
#include "core/hle/service/nx2_video_input_queue.h"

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

TEST_CASE("Movie timing follows displayed frames through buffering, pauses and loops",
          "[nx2][nx2-movie]") {
    Service::Nx2MovieClock clock;
    CHECK_FALSE(clock.Due(99, 0));
    clock.Acquired(100, 10'000, 0, 0, 1, 0);
    clock.Acquired(102, 26'667, 0, 0, 2, 0);
    clock.Acquired(111, 43'333, 0, 0, 3, 0);
    CHECK(clock.Due(120, 0) == 10'020);
    CHECK(clock.Due(16'767, 0) == 26'667);
    clock.Released(16'767, 1, 2, 16'667);
    CHECK(clock.Due(16'767, 0) == 26'667);

    SECTION("a client that holds a picture for several presents controls its own clock") {
        clock.Released(75'000, 4, 1, 16'667);
        CHECK(clock.Due(75'001, 0) == 43'334);
        clock.Released(80'000, 5, 3, 16'667);
        CHECK(clock.Due(80'001, 0) == 43'334);
        clock.Released(97'000, 6, 1, 16'667);
        CHECK(clock.Due(97'001, 0) == 60'334);
    }
    SECTION("a single buffer held for a normal frame interval does not change the clock") {
        clock.SetInterval(43'333, 33'333);
        clock.SetInterval(43'333, 12'000);
        clock.Released(44'000, 3, 3, 16'667);
        CHECK(clock.Due(44'100, 0) == 54'000);
    }
    SECTION("unregistered images cannot steer the clock") {
        clock.Unregister(3);
        clock.Released(500'000, 6, 1, 16'667);
        CHECK(clock.Due(500'010, 0) == 509'910);
    }
    SECTION("a short pause, a gap or a backwards PTS resets the anchor") {
        CHECK_FALSE(clock.Due(16'767, 1));
        clock.Acquired(16'800, 60'000, 1, 1, 2, 16'667);
        CHECK(clock.Due(16'850, 1) == 60'050);
        CHECK_FALSE(clock.Due(1'016'801, 1));
        clock.Acquired(1'016'850, 77'000, 1, 2, 3, 16'667);
        CHECK(clock.Due(1'016'860, 1) == 77'010);
        clock.Acquired(1'016'950, 0, 1, 3, 1, 0);
        CHECK(clock.Due(1'017'000, 1) == 50);
        clock.Reset();
        CHECK_FALSE(clock.Due(1'017'100, 1));
    }
}

TEST_CASE("Movie packet backpressure preserves the compressed stream", "[nx2][nx2-movie]") {
    using Queue = Service::Nx2VideoInputQueue;
    constexpr size_t limit = Queue::Watermark;
    Queue queue;
    for (size_t i = 0; i < limit; ++i) {
        REQUIRE(queue.HasRoom());
        REQUIRE(queue.Submit({{static_cast<u8>(i)}, i, false}));
    }
    REQUIRE_FALSE(queue.HasRoom());
    const Queue::Input busy{{30}, limit, false};
    REQUIRE_FALSE(queue.Submit(busy));
    REQUIRE_FALSE(queue.Submit(busy));
    REQUIRE(queue.Size() == limit);
    for (size_t i = 0; i < limit; ++i) {
        CHECK(queue.Pop().pts == i);
    }
    REQUIRE(queue.HasRoom());
    SECTION("retry accepts a reference frame exactly once") {
        REQUIRE(queue.Submit(busy));
        REQUIRE(queue.Size() == 1);
        CHECK(queue.Pop().data == busy.data);
        CHECK(queue.Empty());
    }
    SECTION("when a retry is skipped, preserve the refused reference before advancing") {
        REQUIRE(queue.Submit({{31}, limit, false}));
        REQUIRE(queue.Size() == 2);
        CHECK(queue.Pop().data == busy.data);
        CHECK(queue.Pop().data.front() == 31);
    }
    SECTION("the final packet drains while readiness stays off") {
        REQUIRE(queue.Submit({{}, limit + 1, true}));
        CHECK_FALSE(queue.HasRoom());
        REQUIRE(queue.Pop().pts == limit);
        CHECK(queue.Pop().end);
        CHECK_FALSE(queue.HasRoom());
        queue.EndDelivered();
        CHECK(queue.HasRoom());
    }
    SECTION("readiness remains off while the next stream is also draining") {
        queue.Clear();
        REQUIRE(queue.Submit({{7}, 1, true}));
        REQUIRE(queue.Submit({{8}, 2, true}));
        CHECK(queue.Pop().end);
        queue.EndDelivered();
        CHECK_FALSE(queue.HasRoom());
        CHECK(queue.Pop().end);
        queue.EndDelivered();
        CHECK(queue.HasRoom());
        queue.Clear();
        queue.EndDelivered();
        CHECK(queue.HasRoom());
    }
    SECTION("flush discards a refused packet too") {
        queue.Clear();
        CHECK(queue.Submit({{87}, 0, false}));
        CHECK(queue.Size() == 1);
        CHECK(queue.Pop().pts == 0);
    }
}

TEST_CASE("Movie clock does not self-accelerate across a burst-fed minute", "[nx2][nx2-movie]") {
    Service::Nx2MovieClock clock;
    constexpr u64 frames = 3600;
    u64 max_error = 0;
    for (u64 i = 0; i < frames; ++i) {
        const u64 acquired = (i / 4) * 4 * 1'000'000 / 60;
        clock.Acquired(static_cast<s64>(acquired), i * 1'000'000 / 60, 0, i, i % 4, 16'667);
        const u64 due = clock.Due(static_cast<s64>(acquired), 0).value_or(~u64{0});
        max_error = (std::max)(max_error, due > acquired ? due - acquired : acquired - due);
    }
    CHECK(max_error == 0);
}

TEST_CASE("Movie streaming does not inherit the Switch 1 card delay", "[nx2][nx2-movie]") {
    using Service::FileSystem::StorageReadTiming;
    using namespace std::chrono_literals;
    constexpr auto hyrule = Common::GameIds::HyruleWarriorsProgramId;
    constexpr auto kart = Common::GameIds::MarioKartWorldProgramId;
    CHECK(StorageReadTiming::For(false, 0).Delay(4096) == 102400ns);
    CHECK(StorageReadTiming::For(false, kart).Delay(1024 * 1024) == 1638400ns);
    CHECK(StorageReadTiming::For(true, kart).Delay(65536) == 0ns);
    CHECK(StorageReadTiming::For(true, 0).Delay(65536) == 0ns);
    CHECK(StorageReadTiming::For(true, hyrule).Delay(65536) == 655360ns);
    CHECK(StorageReadTiming::For(true, hyrule | 0x800).Delay(10'000'000) == 100ms);
    CHECK(StorageReadTiming::For(true, hyrule, 0).Delay(65536) == 0ns);
    CHECK(StorageReadTiming::For(true, kart, 200).Delay(1024 * 1024) == 327680ns);
    CHECK(StorageReadTiming::For(false, 0).Delay(-1) == 0ns);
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
