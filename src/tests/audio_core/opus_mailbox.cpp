// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <thread>
#include <vector>
#include <catch2/catch_test_macros.hpp>

#include "audio_core/opus/hardware_opus.h"
#include "core/core.h"

TEST_CASE("Opus clients share requests and replies without overwriting each other", "[audio_core]") {
    using AudioCore::ADSP::Direction;
    namespace AdspOpus = AudioCore::ADSP::OpusDecoder;
    Core::System system;
    AdspOpus::OpusDecoder decoder{system};
    decoder.Send(Direction::DSP, AdspOpus::Start);
    REQUIRE(decoder.Receive(Direction::Host) == AdspOpus::StartOK);

    AudioCore::OpusDecoder::HardwareOpus first{decoder};
    const auto mono_size = first.GetWorkBufferSize(1);
    REQUIRE(mono_size > 0);

    AudioCore::OpusDecoder::HardwareOpus second{decoder};
    const auto stereo_size = second.GetWorkBufferSize(2);
    REQUIRE(stereo_size > mono_size);
    std::vector<u64> work_buffer((mono_size + sizeof(u64) - 1) / sizeof(u64));
    const auto buffer_size = work_buffer.size() * sizeof(u64);
    REQUIRE(first.InitializeDecodeObject(48000, 0, work_buffer.data(), buffer_size) ==
            Service::Audio::ResultLibOpusBadArg);
    REQUIRE(first.InitializeDecodeObject(48000, 1, work_buffer.data(), buffer_size) ==
            ResultSuccess);
    REQUIRE(first.ShutdownDecodeObject(work_buffer.data(), buffer_size) == ResultSuccess);

    bool mono_ok = true;
    bool stereo_ok = true;
    std::jthread mono([&] {
        for (int i = 0; i < 32; ++i) {
            mono_ok &= first.GetWorkBufferSize(1) == mono_size;
        }
    });
    std::jthread stereo([&] {
        for (int i = 0; i < 32; ++i) {
            stereo_ok &= second.GetWorkBufferSize(2) == stereo_size;
        }
    });
    mono.join();
    stereo.join();
    CHECK(mono_ok);
    CHECK(stereo_ok);
}
