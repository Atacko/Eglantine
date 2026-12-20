// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/effect/effect_info_base.h"
#include "audio_core/renderer/effect/effect_result_state.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {

class EffectContext {
public:
    void Initialize(std::span<EffectInfoBase> effect_infos_, u32 effect_count_,
                    std::span<EffectResultState> result_states_cpu_,
                    std::span<EffectResultState> result_states_dsp_, size_t dsp_state_count);

    EffectInfoBase& GetInfo(const u32 index);

    EffectResultState& GetResultState(const u32 index);

    EffectResultState& GetDspSharedResultState(const u32 index);

    u32 GetCount() const;

    void UpdateStateByDspShared();

private:
    std::span<EffectInfoBase> effect_infos{};
    u32 effect_count{};
    std::span<EffectResultState> result_states_cpu{};
    std::span<EffectResultState> result_states_dsp{};
    size_t dsp_state_count{};
};

}
