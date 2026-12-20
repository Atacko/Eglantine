// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include "common/common_types.h"

namespace Common::Hdr {

enum class Encoding : u32 {
    Srgb = 0,
    Pq2020 = 1,
    ScRgbLinear = 2,
};

enum class OutputMode : u32 {
    Sdr = 0,
    Hdr10 = 1,
    ScRgb = 2,
};

constexpr f32 ScRgbWhiteNits = 80.0f;
constexpr f32 PqMaxNits = 10000.0f;
constexpr u32 ReferencePaperWhiteNits = 203;
constexpr u32 FallbackPeakNits = 1000;
constexpr u32 SdrPeakNits = 400;

struct Rgb {
    f32 r{};
    f32 g{};
    f32 b{};
};

[[nodiscard]] f32 SrgbToLinear(f32 encoded);
[[nodiscard]] f32 LinearToSrgb(f32 linear);
[[nodiscard]] f32 PqEncode(f32 nits);
[[nodiscard]] f32 PqDecode(f32 signal);
[[nodiscard]] constexpr f32 ScRgbEncode(f32 nits) {
    return nits / ScRgbWhiteNits;
}
[[nodiscard]] constexpr f32 ScRgbDecode(f32 value) {
    return value * ScRgbWhiteNits;
}

[[nodiscard]] constexpr u32 ResolvePeakNits(u32 setting, u32 reported) {
    return setting != 0 ? setting : (reported != 0 ? reported : FallbackPeakNits);
}
[[nodiscard]] constexpr u32 ResolvePaperWhiteNits(u32 setting, u32 reported) {
    return setting != 0 ? setting : (reported != 0 ? reported : ReferencePaperWhiteNits);
}

[[nodiscard]] Rgb Bt709ToBt2020(Rgb linear);
[[nodiscard]] Rgb Bt2020ToBt709(Rgb linear);

[[nodiscard]] Rgb DecodeToNits(Rgb encoded, Encoding source, f32 paper_white_nits);

[[nodiscard]] Rgb ToRelative709(Rgb encoded, Encoding source, f32 paper_white_nits);
[[nodiscard]] Rgb FromRelative709(Rgb relative, Encoding source, f32 paper_white_nits);

[[nodiscard]] Rgb ToPostSpace(Rgb encoded, Encoding source, f32 paper_white_nits);
[[nodiscard]] Rgb FromPostSpace(Rgb post, Encoding source, f32 paper_white_nits);

[[nodiscard]] Rgb EnhanceSdr(Rgb linear_nits, f32 paper_white_nits, f32 peak_nits,
                             f32 saturation_percent, f32 highlight_boost_percent);

[[nodiscard]] Rgb ConvertToOutput(Rgb encoded, Encoding source, OutputMode mode,
                                  f32 paper_white_nits, f32 peak_nits,
                                  f32 saturation_percent = 100.0f,
                                  f32 highlight_boost_percent = 0.0f);

[[nodiscard]] Rgb ToneMapToSdr(Rgb encoded, Encoding source, f32 paper_white_nits);

struct NrInput {
    Rgb base;
    Rgb residual;
};
[[nodiscard]] NrInput PqToNrInput(Rgb pq, f32 paper_white_nits);
[[nodiscard]] Rgb NrOutputToPq(Rgb nr_output, Rgb residual, f32 paper_white_nits);

struct ContentMetadata {
    std::array<f32, 2> display_primary_red{0.708f, 0.292f};
    std::array<f32, 2> display_primary_green{0.170f, 0.797f};
    std::array<f32, 2> display_primary_blue{0.131f, 0.046f};
    std::array<f32, 2> white_point{0.3127f, 0.3290f};
    f32 max_luminance{1000.0f};
    f32 min_luminance{0.001f};
    f32 max_content_light_level{0.0f};
    f32 max_frame_average_light_level{0.0f};

    friend bool operator==(const ContentMetadata&, const ContentMetadata&) = default;
};

[[nodiscard]] ContentMetadata DisplayMetadata(f32 peak_nits, f32 min_nits);

struct HostDisplay {
    OutputMode mode{OutputMode::Sdr};
    bool surface_offers_hdr{false};
    u32 peak_nits{0};
    u32 paper_white_nits{ReferencePaperWhiteNits};
    f32 min_nits{0.001f};

    [[nodiscard]] bool Active() const {
        return mode != OutputMode::Sdr;
    }
    friend bool operator==(const HostDisplay&, const HostDisplay&) = default;
};

struct GuestRequest {
    Encoding encoding{Encoding::Srgb};
    bool has_metadata{false};
    ContentMetadata metadata{};
    u64 generation{0};

    [[nodiscard]] bool WantsHdr() const {
        return encoding != Encoding::Srgb;
    }
};

void PublishHostDisplay(const HostDisplay& display);
[[nodiscard]] HostDisplay GetHostDisplay();

void PublishGuestRequest(GuestRequest request);
[[nodiscard]] GuestRequest GetGuestRequest();

void NoteGuestToldHdr(bool told);
[[nodiscard]] bool GuestToldHdr();

void ResetState();

inline constexpr u64 WireFormatSdr = 1;
inline constexpr u64 WireFormatHdr = 2;
struct HdrStatusReply {
    u64 format{WireFormatSdr};
    u16 peak_nits{static_cast<u16>(SdrPeakNits)};
};
[[nodiscard]] HdrStatusReply MakeHdrStatusReply(const HostDisplay& display);
[[nodiscard]] u16 MakePaperWhiteReply(const HostDisplay& display);

}
