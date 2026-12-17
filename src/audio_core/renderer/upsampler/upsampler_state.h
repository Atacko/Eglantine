// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>

#include "common/common_types.h"
#include "common/fixed_point.h"

namespace AudioCore::Renderer {
struct UpsamplerState {
    static constexpr u16 HistorySize = 20;

    Common::FixedPoint<16, 16> ratio;
    std::array<Common::FixedPoint<24, 8>, HistorySize> history;
    u16 window_size;
    u16 history_output_index;
    u16 history_input_index;
    u16 history_start_index;
    u16 history_end_index;
    bool initialized;
    u8 sample_index;
};

}
