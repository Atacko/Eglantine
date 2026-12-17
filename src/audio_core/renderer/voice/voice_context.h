// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/voice/voice_channel_resource.h"
#include "audio_core/renderer/voice/voice_info.h"
#include "audio_core/renderer/voice/voice_state.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class VoiceContext {
public:
    VoiceState& GetDspSharedState(u32 index);

    VoiceChannelResource& GetChannelResource(u32 index);

    void Initialize(std::span<VoiceInfo*> sorted_voice_infos, std::span<VoiceInfo> voice_infos,
                    std::span<VoiceChannelResource> voice_channel_resources,
                    std::span<VoiceState> cpu_states, std::span<VoiceState> dsp_states,
                    u32 voice_count);

    VoiceInfo* GetSortedInfo(u32 index);

    VoiceInfo& GetInfo(u32 index);

    VoiceState& GetState(u32 index);

    u32 GetCount() const;

    u32 GetActiveCount() const;

    void SetActiveCount(u32 active_count);

    void SortInfo();

    void UpdateStateByDspShared();

private:
    std::span<VoiceInfo*> sorted_voice_info{};
    std::span<VoiceInfo> voices{};
    std::span<VoiceChannelResource> channel_resources{};
    std::span<VoiceState> cpu_states{};
    std::span<VoiceState> dsp_states{};
    u32 voice_count{};
    u32 active_count{};
};

}
