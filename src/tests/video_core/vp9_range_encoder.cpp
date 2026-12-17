// SPDX-FileCopyrightText: Copyright 2027 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <random>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "video_core/host1x/codecs/vp9.h"

namespace {
void WriteSample(Tegra::Decoders::VpxRangeEncoder& encoder, unsigned seed, int count) {
    std::mt19937 random(seed);
    for (int i = 0; i < count; ++i) {
        const auto probability = static_cast<s32>(1 + random() % 255);
        const bool bit = (random() & 1) != 0;
        encoder.Write(bit, probability);
    }
}
}

TEST_CASE("VP9 range encoder preserves the legacy bitstream", "[vp9]") {
    Tegra::Decoders::VpxRangeEncoder encoder;
    WriteSample(encoder, 0, 40);
    REQUIRE(encoder.End());
    const std::vector<u8> expected{0x7c, 0x5d, 0x7e, 0x5d, 0x7e, 0x04, 0x41, 0xf0, 0x00};
    CHECK(encoder.GetBuffer() == expected);
}

TEST_CASE("VP9 range encoder reports a carry past the stream bounds", "[vp9]") {
    Tegra::Decoders::VpxRangeEncoder encoder;
    WriteSample(encoder, 479, 400);
    CHECK_FALSE(encoder.End());
}
