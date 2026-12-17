// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "audio_core/common/common.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class VoiceChannelResource {
public:
    struct InParameter {
         u32 id;
         std::array<f32, MaxMixBuffers> mix_volumes;
         bool in_use;
         char unk65[0xB];
    };
    static_assert(sizeof(InParameter) == 0x70,
                  "VoiceChannelResource::InParameter has the wrong size!");

    explicit VoiceChannelResource(u32 id_) : id{id_} {}

    std::array<f32, MaxMixBuffers> mix_volumes{};
    std::array<f32, MaxMixBuffers> prev_mix_volumes{};
    const u32 id;
    bool in_use{};
};

}
