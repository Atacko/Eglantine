// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/mix/mix_info.h"
#include "audio_core/renderer/nodes/edge_matrix.h"
#include "audio_core/renderer/nodes/node_states.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class SplitterContext;

class MixContext {
public:
    void Initialize(std::span<MixInfo*> sorted_mix_infos, std::span<MixInfo> mix_infos, u32 count_,
                    std::span<s32> effect_process_order_buffer, u32 effect_count,
                    std::span<u8> node_states_workbuffer, u64 node_buffer_size,
                    std::span<u8> edge_matrix_workbuffer, u64 edge_matrix_size);

    MixInfo* GetSortedInfo(s32 index);

    void SetSortedInfo(s32 index, MixInfo& mix_info);

    MixInfo* GetInfo(s32 index);

    MixInfo* GetFinalMixInfo();

    s32 GetCount() const;

    void UpdateDistancesFromFinalMix();

    void SortInfo();

    void CalcMixBufferOffset();

    bool TSortInfo(const SplitterContext& splitter_context);

    EdgeMatrix& GetEdgeMatrix();

private:
    std::span<MixInfo*> sorted_mix_infos{};
    std::span<MixInfo> mix_infos{};
    s32 count{};
    std::span<s32> effect_process_order_buffer{};
    u64 effect_count{};
    NodeStates node_states{};
    EdgeMatrix edge_matrix{};
};

}
