// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"

namespace AudioCore::Renderer {

struct PerformanceFrameHeaderVersion1 {
     u32 magic;
     u32 entry_count;
     u32 detail_count;
     u32 next_offset;
     u32 total_processing_time;
     u32 frame_index;
};
static_assert(sizeof(PerformanceFrameHeaderVersion1) == 0x18,
              "PerformanceFrameHeaderVersion1 has the wrong size!");

struct PerformanceFrameHeaderVersion2 {
     u32 magic;
     u32 entry_count;
     u32 detail_count;
     u32 next_offset;
     u32 total_processing_time;
     u32 voices_dropped;
     u64 start_time;
     u32 frame_index;
     bool render_time_exceeded;
     char unk25[0xB];
};
static_assert(sizeof(PerformanceFrameHeaderVersion2) == 0x30,
              "PerformanceFrameHeaderVersion2 has the wrong size!");

}
