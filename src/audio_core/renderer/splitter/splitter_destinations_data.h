// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <span>

#include "audio_core/common/common.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class SplitterDestinationData {
public:
    struct BiquadFilterParameter2 {
         bool enabled;
         u8 reserved1;
         u8 reserved2;
         u8 reserved3;
         std::array<f32, 3> numerator;
         std::array<f32, 2> denominator;
    };
    static_assert(sizeof(BiquadFilterParameter2) == 0x18,
                  "BiquadFilterParameter2 has the wrong size!");

    struct BiquadFilterParameterLegacy {
         bool enabled;
         std::array<s16, 3> b;
         std::array<s16, 2> a;
    };
    static_assert(sizeof(BiquadFilterParameterLegacy) == 0xC,
                  "BiquadFilterParameterLegacy has the wrong size!");

    struct InParameter {
         u32 magic;
         s32 id;
         std::array<f32, MaxMixBuffers> mix_volumes;
         u32 mix_id;
         bool in_use;
         bool reset_prev_volume;
    };
    static_assert(sizeof(InParameter) == 0x70,
                  "SplitterDestinationData::InParameter has the wrong size!");

    struct InParameterVersion2a {
         u32 magic;
         s32 id;
         std::array<f32, MaxMixBuffers> mix_volumes;
         u32 mix_id;
         std::array<SplitterDestinationData::BiquadFilterParameterLegacy, MaxBiquadFilters>
            biquad_filters;
         bool in_use;
         bool reset_prev_volume;
         u8 reserved[10];
    };
    static_assert(sizeof(InParameterVersion2a) == 0x90,
                  "SplitterDestinationData::InParameterVersion2a has the wrong size!");

    struct InParameterVersion2b {
         u32 magic;
         s32 id;
         std::array<f32, MaxMixBuffers> mix_volumes;
         u32 mix_id;
         std::array<SplitterDestinationData::BiquadFilterParameter2, MaxBiquadFilters>
            biquad_filters;
         bool in_use;
         bool reset_prev_volume;
         u8 reserved[10];
    };
    static_assert(sizeof(InParameterVersion2b) == 0xA8,
                  "SplitterDestinationData::InParameterVersion2b has the wrong size!");

    SplitterDestinationData(s32 id);

    void ClearMixVolume();

    s32 GetId() const;

    bool IsConfigured() const;

    s32 GetMixId() const;

    f32 GetMixVolume(u32 index) const;

    std::span<f32> GetMixVolume();

    f32 GetMixVolumePrev(u32 index) const;

    std::span<f32> GetMixVolumePrev();

    void Update(const InParameter& params);

    void MarkAsNeedToUpdateInternalState();

    void UpdateInternalState();

    SplitterDestinationData* GetNext() const;

    void SetNext(SplitterDestinationData* next);

    std::span<BiquadFilterParameter2> GetBiquadFilters();

    std::span<const BiquadFilterParameter2> GetBiquadFilters() const;

private:
    friend class SplitterContext;
    const s32 id;
    s32 destination_id{UnusedMixId};
    std::array<f32, MaxMixBuffers> mix_volumes{0.0f};
    std::array<f32, MaxMixBuffers> prev_mix_volumes{0.0f};
    std::array<BiquadFilterParameter2, MaxBiquadFilters> biquad_filters{};
    SplitterDestinationData* next{};
    bool in_use{};
    bool need_update{};
};

}
