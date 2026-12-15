// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <memory>
#include <span>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "audio_core/sink/sink_stream.h"
#include "core/core.h"

namespace {

using AudioCore::TargetSampleCount;
using AudioCore::Sink::SinkBuffer;
using AudioCore::Sink::SinkStream;
using AudioCore::Sink::StreamType;

class TestOutputStream final : public SinkStream {
public:
    explicit TestOutputStream(Core::System& system, u32 channels = 2)
        : SinkStream{system, StreamType::Out} {
        device_channels = system_channels = channels;
        Start();
    }

    void Start(bool = false) override {
        paused = false;
    }

    void Stop() override {
        SignalPause();
    }
};

bool Silent(std::span<const s16> samples) {
    return std::ranges::all_of(samples, [](s16 sample) { return sample == 0; });
}

} // namespace

TEST_CASE("Audio output conceals short gaps and fades out during a longer stall", "[audio_core]") {
    Core::System system;
    auto stream = std::make_unique<TestOutputStream>(system);
    stream->ProcessAudioOutAndRender({}, 0);

    std::array<s16, 8> pcm{100, -200, 1000, -1100, 2000, -2200, 3000, -3300};
    SinkBuffer buffer{.frames = 4};
    stream->AppendBuffer(buffer, pcm);
    std::array<s16, 12> output{};
    stream->ProcessAudioOutAndRender(output, output.size() / 2);
    REQUIRE(std::ranges::equal(std::span{output}.first(pcm.size()), pcm));
    CHECK(output[8] > output[10]);
    CHECK(output[10] > 0);
    CHECK(output[9] < output[11]);
    CHECK(output[11] < 0);

    std::vector<s16> stall((TargetSampleCount * 6 - 1) * 2, 1);
    stream->ProcessAudioOutAndRender(stall, stall.size() / 2);
    CHECK(Silent(std::span{stall}.last(4)));
    CHECK(stream->GetExpectedPlayedSampleCount() == TargetSampleCount * 5 + buffer.frames);

    std::vector<s16> next(TargetSampleCount * 2, 1200);
    buffer.frames = TargetSampleCount;
    stream->AppendBuffer(buffer, next);
    std::vector<s16> recovery(next.size());
    constexpr std::size_t FirstRecoveryFrames = TargetSampleCount / 4;
    auto first_recovery = std::span{recovery}.first(FirstRecoveryFrames * 2);
    auto rest_recovery = std::span{recovery}.subspan(first_recovery.size());
    stream->ProcessAudioOutAndRender(first_recovery, first_recovery.size() / 2);
    stream->ProcessAudioOutAndRender(rest_recovery, rest_recovery.size() / 2);
    CHECK(recovery.front() > 0);
    CHECK(recovery.front() < next.front());
    CHECK(rest_recovery.front() - first_recovery.back() == 10);
    CHECK(recovery.back() == next.back());
}

TEST_CASE("Audio output does not replay its old tail after a pause, clear, or mute", "[audio_core]") {
    Core::System system;
    auto stream = std::make_unique<TestOutputStream>(system);
    std::array<s16, 2> pcm{1000, -2000};
    SinkBuffer buffer{.frames = 1};
    stream->AppendBuffer(buffer, pcm);
    std::array<s16, 2> output{};
    stream->ProcessAudioOutAndRender(output, 1);
    REQUIRE(output == pcm);
    SECTION("pause and restart without an intervening callback") {
        stream->Stop();
        stream->Start();
    }
    SECTION("clear queued audio") {
        stream->ClearQueue();
    }
    SECTION("mute and unmute") {
        stream->SetSystemVolume(0.0f);
        stream->ProcessAudioOutAndRender(output, 1);
        CHECK(Silent(output));
        stream->SetSystemVolume(1.0f);
    }
    output.fill(1);
    stream->ProcessAudioOutAndRender(output, 1);
    CHECK(Silent(output));
    stream->AppendBuffer(buffer, pcm);
    stream->ProcessAudioOutAndRender(output, 1);
    CHECK(output == pcm);
}

TEST_CASE("An oversized output buffer preserves the next buffer's channels and timing", "[audio_core]") {
    constexpr std::size_t Channels = 6;
    constexpr std::size_t FirstFrames = 0x10000 / Channels + 3;
    Core::System system;
    auto stream = std::make_unique<TestOutputStream>(system, Channels);
    std::vector<s16> pcm(FirstFrames * Channels, 3000);
    SinkBuffer first{.frames = FirstFrames};
    stream->AppendBuffer(first, pcm);
    constexpr std::size_t FirstCallback = TargetSampleCount;
    stream->ProcessAudioOutAndRender(std::span{pcm}.first(FirstCallback * Channels), FirstCallback);

    constexpr std::array<s16, Channels> Expected{1300, -2400, 3500, -4600, 5700, -6800};
    std::vector<s16> next(TargetSampleCount * Channels);
    for (std::size_t frame = 0; frame < TargetSampleCount; ++frame) {
        std::ranges::copy(Expected, next.data() + frame * Channels);
    }
    SinkBuffer second{.frames = TargetSampleCount};
    stream->AppendBuffer(second, next);
    std::vector<s16> output((FirstFrames - FirstCallback + TargetSampleCount) * Channels);
    stream->ProcessAudioOutAndRender(output, output.size() / Channels);
    CHECK(std::ranges::equal(std::span{output}.last(Channels), Expected));
    stream->ProcessAudioOutAndRender(next, TargetSampleCount);
    CHECK(stream->GetExpectedPlayedSampleCount() == TargetSampleCount * 6 + FirstFrames);
}
