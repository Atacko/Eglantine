// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>
#include <string>

#include "audio_core/renderer/splitter/splitter_destinations_data.h"
#include "audio_core/renderer/splitter/splitter_info.h"
#include "common/common_types.h"

namespace Common::SaveState {
class Archive;
}

namespace AudioCore {
struct AudioRendererParameterInternal;
class WorkbufferAllocator;

namespace Renderer {
class BehaviorInfo;

class SplitterContext {
    struct InParameterHeader {
         u32 magic;
         s32 info_count;
         s32 destination_count;
         char unk0C[0x14];
    };
    static_assert(sizeof(InParameterHeader) == 0x20,
                  "SplitterContext::InParameterHeader has the wrong size!");

public:
    SplitterDestinationData* GetDestinationData(s32 splitter_id, s32 destination_id);

    SplitterInfo& GetInfo(s32 index);

    u32 GetDataCount() const;

    u32 GetInfoCount() const;

    SplitterDestinationData& GetData(u32 index);

    bool UsingSplitter() const;

    void CaptureForSaveState(Common::SaveState::Archive& ar) const;
    bool RestoreForSaveState(Common::SaveState::Archive& ar, s32 mix_count, std::string& error,
                             bool apply = true);

    void ClearAllNewConnectionFlag();

    bool Initialize(const BehaviorInfo& behavior, const AudioRendererParameterInternal& params,
                    WorkbufferAllocator& allocator);

    bool Update(const u8* input);

    u32 UpdateInfo(const u8* input, u32 offset, u32 splitter_count);

    u32 UpdateData(const u8* input, u32 offset, u32 destination_count);

    void UpdateInternalState();

    void RecomposeDestination(SplitterInfo& out_info, const SplitterInfo::InParameter* info_header);

    u32 GetDestCountPerInfoForCompat() const;

    static u64 CalcWorkBufferSize(const BehaviorInfo& behavior,
                                  const AudioRendererParameterInternal& params);

private:
    void Setup(std::span<SplitterInfo> splitter_infos, u32 splitter_info_count,
               SplitterDestinationData* splitter_destinations, u32 destination_count,
               bool splitter_bug_fixed, const BehaviorInfo& behavior);

    std::span<SplitterInfo> splitter_infos{};
    s32 info_count{};
    SplitterDestinationData* splitter_destinations{};
    s32 destinations_count{};
    bool splitter_bug_fixed{};
    bool splitter_prev_volume_reset_supported{};
    bool splitter_biquad_param_supported{};
    bool splitter_float_coeff_supported{};
};

}
}
