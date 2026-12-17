// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_funcs.h"
#include "common/common_types.h"

namespace AudioCore::OpusDecoder {
constexpr size_t OpusStreamCountMax = 255;
constexpr size_t MaxChannels = 2;

struct OpusParameters {
     u32 sample_rate;
     u32 channel_count;
};
static_assert(sizeof(OpusParameters) == 0x8, "OpusParameters has the wrong size!");

struct OpusParametersEx {
     u32 sample_rate;
     u32 channel_count;
     bool use_large_frame_size;
     INSERT_PADDING_BYTES_NOINIT(7);
};
static_assert(sizeof(OpusParametersEx) == 0x10, "OpusParametersEx has the wrong size!");

struct OpusMultiStreamParameters {
     u32 sample_rate;
     u32 channel_count;
     u32 total_stream_count;
     u32 stereo_stream_count;
     std::array<u8, OpusStreamCountMax + 1> mappings;
};
static_assert(sizeof(OpusMultiStreamParameters) == 0x110,
              "OpusMultiStreamParameters has the wrong size!");

struct OpusMultiStreamParametersEx {
     u32 sample_rate;
     u32 channel_count;
     u32 total_stream_count;
     u32 stereo_stream_count;
     bool use_large_frame_size;
     INSERT_PADDING_BYTES_NOINIT(7);
     std::array<u8, OpusStreamCountMax + 1> mappings;
};
static_assert(sizeof(OpusMultiStreamParametersEx) == 0x118,
              "OpusMultiStreamParametersEx has the wrong size!");

struct OpusPacketHeader {
     u32 size;
     u32 final_range;
};
static_assert(sizeof(OpusPacketHeader) == 0x8, "OpusPacketHeader has the wrong size!");
}
