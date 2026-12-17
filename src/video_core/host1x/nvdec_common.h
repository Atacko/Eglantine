// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>
#include <type_traits>

#include "common/bit_field.h"
#include "common/common_funcs.h"
#include "common/common_types.h"

namespace Tegra::Host1x::NvdecCommon {

enum class VideoCodec : u64 {
    None = 0x0,
    H264 = 0x3,
    VP8 = 0x5,
    H265 = 0x7,
    VP9 = 0x9,
    AV1 = 0xA,
};

struct Offset {
    constexpr u64 Address() const noexcept {
        return offset << 8;
    }

private:
    u64 offset;
};
static_assert(std::is_trivial_v<Offset>, "Offset must be trivial");
static_assert(sizeof(Offset) == 0x8, "Offset has the wrong size!");

struct NvdecRegisters {
    static constexpr std::size_t NUM_REGS = 0x178;

    union {
        struct {
            INSERT_PADDING_WORDS_NOINIT(256);
            VideoCodec set_codec_id;
            INSERT_PADDING_WORDS_NOINIT(126);
            u64 execute;
            INSERT_PADDING_WORDS_NOINIT(126);
            struct {
                union {
                    BitField<0, 3, VideoCodec> codec;
                    BitField<4, 1, u64> gp_timer_on;
                    BitField<13, 1, u64> mb_timer_on;
                    BitField<14, 1, u64> intra_frame_pslc;
                    BitField<17, 1, u64> all_intra_frame;
                };
            } control_params;
            Offset picture_info_offset;
            Offset frame_bitstream_offset;
            u64 frame_number;
            Offset h264_slice_data_offsets;
            Offset h264_mv_dump_offset;
            INSERT_PADDING_WORDS_NOINIT(6);
            Offset frame_stats_offset;
            Offset h264_last_surface_luma_offset;
            Offset h264_last_surface_chroma_offset;
            std::array<Offset, 17> surface_luma_offsets;
            std::array<Offset, 17> surface_chroma_offsets;
            Offset pic_scratch_buf_offset;
            Offset external_mvbuffer_offset;
            INSERT_PADDING_WORDS_NOINIT(32);
            Offset h264_mbhist_buffer_offset;
            INSERT_PADDING_WORDS_NOINIT(30);
            Offset vp8_prob_data_offset;
            Offset vp8_header_partition_buf_offset;
            INSERT_PADDING_WORDS_NOINIT(28);
            Offset hvec_scalist_list_offset;
            Offset hvec_tile_sizes_offset;
            Offset hvec_filter_buffer_offset;
            Offset hvec_sao_buffer_offset;
            Offset hvec_slice_info_buffer_offset;
            Offset hvec_slice_group_index_offset;
            INSERT_PADDING_WORDS_NOINIT(20);
            Offset vp9_prob_tab_buffer_offset;
            Offset vp9_ctx_counter_buffer_offset;
            Offset vp9_segment_read_buffer_offset;
            Offset vp9_segment_write_buffer_offset;
            Offset vp9_tile_size_buffer_offset;
            Offset vp9_col_mvwrite_buffer_offset;
            Offset vp9_col_mvread_buffer_offset;
            Offset vp9_filter_buffer_offset;
        };
        std::array<u64, NUM_REGS> reg_array;
    };
};
static_assert(sizeof(NvdecRegisters) == (0xBC0), "NvdecRegisters is incorrect size");

#define ASSERT_REG_POSITION(field_name, position)                                                  \
    static_assert(offsetof(NvdecRegisters, field_name) == position * sizeof(u64),                  \
                  "Field " #field_name " has invalid position")

ASSERT_REG_POSITION(set_codec_id, 0x80);
ASSERT_REG_POSITION(execute, 0xC0);
ASSERT_REG_POSITION(control_params, 0x100);
ASSERT_REG_POSITION(picture_info_offset, 0x101);
ASSERT_REG_POSITION(frame_bitstream_offset, 0x102);
ASSERT_REG_POSITION(frame_number, 0x103);
ASSERT_REG_POSITION(h264_slice_data_offsets, 0x104);
ASSERT_REG_POSITION(frame_stats_offset, 0x109);
ASSERT_REG_POSITION(h264_last_surface_luma_offset, 0x10A);
ASSERT_REG_POSITION(h264_last_surface_chroma_offset, 0x10B);
ASSERT_REG_POSITION(surface_luma_offsets, 0x10C);
ASSERT_REG_POSITION(surface_chroma_offsets, 0x11D);
ASSERT_REG_POSITION(vp8_prob_data_offset, 0x150);
ASSERT_REG_POSITION(vp8_header_partition_buf_offset, 0x151);
ASSERT_REG_POSITION(vp9_prob_tab_buffer_offset, 0x170);
ASSERT_REG_POSITION(vp9_ctx_counter_buffer_offset, 0x171);
ASSERT_REG_POSITION(vp9_segment_read_buffer_offset, 0x172);
ASSERT_REG_POSITION(vp9_segment_write_buffer_offset, 0x173);
ASSERT_REG_POSITION(vp9_col_mvwrite_buffer_offset, 0x175);
ASSERT_REG_POSITION(vp9_col_mvread_buffer_offset, 0x176);

#undef ASSERT_REG_POSITION

}
