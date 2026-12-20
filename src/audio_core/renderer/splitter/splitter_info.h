// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "audio_core/renderer/splitter/splitter_destinations_data.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class SplitterInfo {
public:
    struct InParameter {
         u32 magic;
         s32 id;
         u32 sample_rate;
         u32 destination_count;
    };
    static_assert(sizeof(InParameter) == 0x10, "SplitterInfo::InParameter has the wrong size!");

    explicit SplitterInfo(s32 id);

    static void InitializeInfos(SplitterInfo* splitters, u32 count);

    u32 Update(const InParameter* params);

    SplitterDestinationData* GetData(u32 id);

    u32 GetDestinationCount() const;

    void SetDestinationCount(u32 count);

    bool HasNewConnection() const;

    void ClearNewConnectionFlag();

    void SetNewConnectionFlag();

    void UpdateInternalState();

    void SetDestinations(SplitterDestinationData* destinations);

private:
    friend class SplitterContext;
    s32 id;
    u32 sample_rate{};
    u32 destination_count{};
    bool has_new_connection{true};
    SplitterDestinationData* destinations{};
    u32 channel_count{};
};

}
