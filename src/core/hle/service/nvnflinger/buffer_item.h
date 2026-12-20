// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-FileCopyrightText: Copyright 2014 The Android Open Source Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>

#include "common/common_types.h"
#include "common/math_util.h"
#include "core/hle/service/nvnflinger/ui/fence.h"
#include "core/hle/service/nvnflinger/window.h"

namespace Service::android {

class GraphicBuffer;

class BufferItem final {
public:
    constexpr BufferItem() = default;

    std::shared_ptr<GraphicBuffer> graphic_buffer;
    Fence fence;
    Common::Rectangle<s32> crop;
    NativeWindowTransform transform{};
    u32 scaling_mode{};
    s64 timestamp{};
    bool is_auto_timestamp{};
    u64 frame_number{};

    static constexpr s32 INVALID_BUFFER_SLOT = -1;
    union {
        s32 slot{INVALID_BUFFER_SLOT};
        s32 buf;
    };

    bool is_droppable{};
    bool acquire_called{};
    bool transform_to_display_inverse{};
    s32 swap_interval{};
};

}
