// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <mutex>
#include <span>

#include "audio_core/renderer/upsampler/upsampler_info.h"
#include "common/common_types.h"

namespace AudioCore::Renderer {
class UpsamplerManager {
public:
    UpsamplerManager(u32 count, std::span<UpsamplerInfo> infos, std::span<s32> workbuffer);

    UpsamplerInfo* Allocate();

    void Free(UpsamplerInfo* info);

private:
    const u32 count;
    std::span<UpsamplerInfo> upsampler_infos;
    std::span<s32> workbuffer;
    std::mutex lock{};
};

}
