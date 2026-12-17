// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "audio_core/renderer/sink/sink_info_base.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class SinkContext {
public:
    void Initialize(std::span<SinkInfoBase> sink_infos, u32 sink_count);

    SinkInfoBase* GetInfo(u32 index);

    u32 GetCount() const;

private:
    std::span<SinkInfoBase> sink_infos{};
    u32 sink_count{};
};

}
