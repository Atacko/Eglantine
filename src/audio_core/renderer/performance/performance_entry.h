// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace AudioCore::Renderer {

enum class PerformanceEntryType : u8 {
    Invalid,
    Voice,
    SubMix,
    FinalMix,
    Sink,
};

struct PerformanceEntryVersion1 {
     u32 node_id;
     u32 start_time;
     u32 processed_time;
     PerformanceEntryType entry_type;
};
static_assert(sizeof(PerformanceEntryVersion1) == 0x10,
              "PerformanceEntryVersion1 has the wrong size!");

struct PerformanceEntryVersion2 {
     u32 node_id;
     u32 start_time;
     u32 processed_time;
     PerformanceEntryType entry_type;
     char unk0D[0xB];
};
static_assert(sizeof(PerformanceEntryVersion2) == 0x18,
              "PerformanceEntryVersion2 has the wrong size!");

}
