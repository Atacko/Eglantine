// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#pragma once

#include "common/common_types.h"

namespace VideoCommon::Nvn {


namespace StateBits {

[[nodiscard]] constexpr u64 Mask(u32 width) {
    return (u64{1} << width) - 1;
}
[[nodiscard]] constexpr u64 Extract(u64 word, u32 shift, u32 width) {
    return (word >> shift) & Mask(width);
}
[[nodiscard]] constexpr u64 Insert(u64 word, u32 shift, u32 width, u64 value) {
    return (word & ~(Mask(width) << shift)) | ((value & Mask(width)) << shift);
}

}

#define NVN_STATE_FIELD(Name, Word, Shift, Width)                                                  \
    static constexpr u32 Name##_SHIFT = Shift;                                                     \
    static constexpr u32 Name##_WIDTH = Width;                                                     \
    [[nodiscard]] static constexpr u32 Name(Word word) {                                           \
        return static_cast<u32>(StateBits::Extract(word, Shift, Width));                           \
    }                                                                                              \
    [[nodiscard]] static constexpr Word With##Name(Word word, u64 value) {                         \
        return static_cast<Word>(StateBits::Insert(word, Shift, Width, value));                    \
    }

inline constexpr u32 STATE_FACE_NONE = 0;
inline constexpr u32 STATE_FACE_FRONT = 1;
inline constexpr u32 STATE_FACE_BACK = 2;
inline constexpr u32 STATE_BLEND_FUNC_ZERO = 1;
inline constexpr u32 STATE_BLEND_FUNC_ONE = 2;
inline constexpr u32 STATE_BLEND_EQUATION_ADD = 1;
inline constexpr u32 STATE_LOGIC_OP_COPY = 3;
inline constexpr u32 STATE_ALPHA_FUNC_ALWAYS = 8;
inline constexpr u32 STATE_FRONT_FACE_CCW = 1;
inline constexpr u32 STATE_POLYGON_MODE_FILL = 2;
inline constexpr u32 STATE_DEPTH_FUNC_LESS = 2;
inline constexpr u32 STATE_STENCIL_FUNC_ALWAYS = 8;
inline constexpr u32 STATE_STENCIL_OP_KEEP = 1;
inline constexpr u32 STATE_BLEND_ADVANCED_MODE_MAX = 0x32;

struct BlendState {
    using Word = u64;
    static constexpr u32 SIZE = 8;

    NVN_STATE_FIELD(TargetIndex, u64, 0, 3)
    NVN_STATE_FIELD(SrcRgbFunc, u64, 3, 7)
    NVN_STATE_FIELD(DstRgbFunc, u64, 10, 7)
    NVN_STATE_FIELD(SrcAlphaFunc, u64, 17, 7)
    NVN_STATE_FIELD(DstAlphaFunc, u64, 24, 7)
    NVN_STATE_FIELD(RgbEquation, u64, 31, 3)
    NVN_STATE_FIELD(AlphaEquation, u64, 34, 3)
    NVN_STATE_FIELD(AdvancedMode, u64, 37, 6)
    NVN_STATE_FIELD(AdvancedNotPremultiplied, u64, 43, 1)
    NVN_STATE_FIELD(AdvancedOverlap, u64, 44, 2)
    NVN_STATE_FIELD(AdvancedNotNormalizedDst, u64, 46, 1)

    [[nodiscard]] static constexpr u32 SanitizeAdvancedMode(u32 mode) {
        return mode <= STATE_BLEND_ADVANCED_MODE_MAX ? mode : 0;
    }

    [[nodiscard]] static constexpr u64 Defaults() {
        u64 word = 0;
        word = WithSrcRgbFunc(word, STATE_BLEND_FUNC_ONE);
        word = WithDstRgbFunc(word, STATE_BLEND_FUNC_ZERO);
        word = WithSrcAlphaFunc(word, STATE_BLEND_FUNC_ONE);
        word = WithDstAlphaFunc(word, STATE_BLEND_FUNC_ZERO);
        word = WithRgbEquation(word, STATE_BLEND_EQUATION_ADD);
        word = WithAlphaEquation(word, STATE_BLEND_EQUATION_ADD);
        return word;
    }
};

struct ColorState {
    using Word = u32;
    static constexpr u32 SIZE = 4;
    static constexpr u32 TARGETS = 8;

    NVN_STATE_FIELD(BlendEnableMask, u32, 0, 8)
    NVN_STATE_FIELD(LogicOp, u32, 8, 4)
    NVN_STATE_FIELD(AlphaFunc, u32, 12, 4)

    [[nodiscard]] static constexpr bool BlendEnabled(u32 word, s32 target) {
        return target >= 0 && target < static_cast<s32>(TARGETS) &&
               ((BlendEnableMask(word) >> target) & 1) != 0;
    }
    [[nodiscard]] static constexpr u32 WithBlendEnabled(u32 word, s32 target, bool enable) {
        if (target < 0 || target >= static_cast<s32>(TARGETS)) {
            return word;
        }
        const u32 mask = BlendEnableMask(word);
        const u32 bit = u32{1} << target;
        return WithBlendEnableMask(word, enable ? (mask | bit) : (mask & ~bit));
    }

    [[nodiscard]] static constexpr u32 Defaults() {
        u32 word = 0;
        word = WithLogicOp(word, STATE_LOGIC_OP_COPY);
        word = WithAlphaFunc(word, STATE_ALPHA_FUNC_ALWAYS);
        return word;
    }
};

struct ChannelMaskState {
    using Word = u32;
    static constexpr u32 SIZE = 4;
    static constexpr u32 TARGETS = 8;

    [[nodiscard]] static constexpr u32 Channels(u32 word, s32 target) {
        if (target < 0 || target >= static_cast<s32>(TARGETS)) {
            return 0;
        }
        return (word >> (4 * target)) & 0xF;
    }
    [[nodiscard]] static constexpr u32 WithChannels(u32 word, s32 target, u32 nibble) {
        if (target < 0 || target >= static_cast<s32>(TARGETS)) {
            return word;
        }
        return (word & ~(u32{0xF} << (4 * target))) | ((nibble & 0xF) << (4 * target));
    }
    [[nodiscard]] static constexpr u32 PackChannels(bool r, bool g, bool b, bool a) {
        return (r ? 1u : 0u) | (g ? 2u : 0u) | (b ? 4u : 0u) | (a ? 8u : 0u);
    }

    [[nodiscard]] static constexpr u32 Defaults() {
        return 0xFFFF'FFFFu;
    }
};

struct MultisampleState {
    static constexpr u32 SIZE = 10;
    static constexpr u32 OFFSET_ENABLE = 0;
    static constexpr u32 OFFSET_SAMPLES = 1;
    static constexpr u32 OFFSET_ALPHA_TO_COVERAGE = 2;
    static constexpr u32 OFFSET_ALPHA_TO_COVERAGE_DITHER = 3;
    static constexpr u32 OFFSET_RASTER_SAMPLES = 4;
    static constexpr u32 OFFSET_COVERAGE_MODULATION_MODE = 5;
    static constexpr u32 OFFSET_COVERAGE_TO_COLOR_ENABLE = 6;
    static constexpr u32 OFFSET_COVERAGE_TO_COLOR_OUTPUT = 7;
    static constexpr u32 OFFSET_SAMPLE_LOCATIONS_ENABLE = 8;
    static constexpr u32 OFFSET_SAMPLE_LOCATIONS_GRID_ENABLE = 9;
    static constexpr u32 OFFSET_COVERAGE_TRUNCATION_ENABLE = 10;
    static constexpr u32 DEFAULTS_SIZE = 11;

    [[nodiscard]] static constexpr bool Enable(const u8* bytes) {
        return bytes[OFFSET_ENABLE] != 0;
    }
    [[nodiscard]] static constexpr u32 Samples(const u8* bytes) {
        return bytes[OFFSET_SAMPLES];
    }
    [[nodiscard]] static constexpr bool AlphaToCoverage(const u8* bytes) {
        return bytes[OFFSET_ALPHA_TO_COVERAGE] != 0;
    }
    [[nodiscard]] static constexpr bool AlphaToCoverageDither(const u8* bytes) {
        return bytes[OFFSET_ALPHA_TO_COVERAGE_DITHER] != 0;
    }
    [[nodiscard]] static constexpr u32 RasterSamples(const u8* bytes) {
        return bytes[OFFSET_RASTER_SAMPLES];
    }
    [[nodiscard]] static constexpr u32 CoverageModulationMode(const u8* bytes) {
        return bytes[OFFSET_COVERAGE_MODULATION_MODE];
    }
    [[nodiscard]] static constexpr bool CoverageToColorEnable(const u8* bytes) {
        return bytes[OFFSET_COVERAGE_TO_COLOR_ENABLE] != 0;
    }
    [[nodiscard]] static constexpr u32 CoverageToColorOutput(const u8* bytes) {
        return bytes[OFFSET_COVERAGE_TO_COLOR_OUTPUT];
    }
    [[nodiscard]] static constexpr bool SampleLocationsEnable(const u8* bytes) {
        return bytes[OFFSET_SAMPLE_LOCATIONS_ENABLE] != 0;
    }
    [[nodiscard]] static constexpr bool SampleLocationsGridEnable(const u8* bytes) {
        return bytes[OFFSET_SAMPLE_LOCATIONS_GRID_ENABLE] != 0;
    }
    [[nodiscard]] static constexpr bool CoverageTruncationEnable(const u8* bytes) {
        return bytes[OFFSET_COVERAGE_TRUNCATION_ENABLE] != 0;
    }
};

struct PolygonState {
    using Word = u32;
    static constexpr u32 SIZE = 4;

    NVN_STATE_FIELD(CullFace, u32, 0, 2)
    NVN_STATE_FIELD(FrontFace, u32, 2, 1)
    NVN_STATE_FIELD(PolygonMode, u32, 3, 2)
    NVN_STATE_FIELD(OffsetEnables, u32, 5, 3)

    [[nodiscard]] static constexpr u32 Defaults() {
        u32 word = 0;
        word = WithCullFace(word, STATE_FACE_NONE);
        word = WithFrontFace(word, STATE_FRONT_FACE_CCW);
        word = WithPolygonMode(word, STATE_POLYGON_MODE_FILL);
        return word;
    }
};

struct DepthStencilState {
    using Word = u64;
    static constexpr u32 SIZE = 8;

    NVN_STATE_FIELD(DepthTestEnable, u64, 0, 1)
    NVN_STATE_FIELD(DepthWriteEnable, u64, 1, 1)
    NVN_STATE_FIELD(DepthFunc, u64, 2, 4)
    NVN_STATE_FIELD(StencilTestEnable, u64, 6, 1)
    NVN_STATE_FIELD(FrontStencilFunc, u64, 7, 4)
    NVN_STATE_FIELD(BackStencilFunc, u64, 11, 4)
    NVN_STATE_FIELD(FrontFailOp, u64, 15, 4)
    NVN_STATE_FIELD(FrontDepthFailOp, u64, 19, 4)
    NVN_STATE_FIELD(FrontDepthPassOp, u64, 23, 4)
    NVN_STATE_FIELD(BackFailOp, u64, 27, 4)
    NVN_STATE_FIELD(BackDepthFailOp, u64, 31, 4)
    NVN_STATE_FIELD(BackDepthPassOp, u64, 35, 4)

    [[nodiscard]] static constexpr bool ReadsBackFace(u32 face) {
        return face == STATE_FACE_BACK;
    }
    [[nodiscard]] static constexpr u32 StencilFunc(u64 word, bool back) {
        return back ? BackStencilFunc(word) : FrontStencilFunc(word);
    }
    [[nodiscard]] static constexpr u32 FailOp(u64 word, bool back) {
        return back ? BackFailOp(word) : FrontFailOp(word);
    }
    [[nodiscard]] static constexpr u32 DepthFailOp(u64 word, bool back) {
        return back ? BackDepthFailOp(word) : FrontDepthFailOp(word);
    }
    [[nodiscard]] static constexpr u32 DepthPassOp(u64 word, bool back) {
        return back ? BackDepthPassOp(word) : FrontDepthPassOp(word);
    }
    [[nodiscard]] static constexpr u64 WithStencilFunc(u64 word, u32 face, u32 func) {
        if ((face & STATE_FACE_FRONT) != 0) {
            word = WithFrontStencilFunc(word, func);
        }
        if ((face & STATE_FACE_BACK) != 0) {
            word = WithBackStencilFunc(word, func);
        }
        return word;
    }
    [[nodiscard]] static constexpr u64 WithStencilOps(u64 word, u32 face, u32 fail, u32 depth_fail,
                                                      u32 depth_pass) {
        if ((face & STATE_FACE_FRONT) != 0) {
            word = WithFrontFailOp(word, fail);
            word = WithFrontDepthFailOp(word, depth_fail);
            word = WithFrontDepthPassOp(word, depth_pass);
        }
        if ((face & STATE_FACE_BACK) != 0) {
            word = WithBackFailOp(word, fail);
            word = WithBackDepthFailOp(word, depth_fail);
            word = WithBackDepthPassOp(word, depth_pass);
        }
        return word;
    }

    [[nodiscard]] static constexpr u64 Defaults() {
        u64 word = 0;
        word = WithDepthWriteEnable(word, 1);
        word = WithDepthFunc(word, STATE_DEPTH_FUNC_LESS);
        word = WithStencilFunc(word, STATE_FACE_FRONT | STATE_FACE_BACK, STATE_STENCIL_FUNC_ALWAYS);
        word = WithStencilOps(word, STATE_FACE_FRONT | STATE_FACE_BACK, STATE_STENCIL_OP_KEEP,
                              STATE_STENCIL_OP_KEEP, STATE_STENCIL_OP_KEEP);
        return word;
    }
};

struct VertexAttribState {
    using Word = u32;
    static constexpr u32 SIZE = 4;
    static constexpr u32 MAX_OFFSET = (1u << 19) - 1;

    NVN_STATE_FIELD(Format, u32, 0, 8)
    NVN_STATE_FIELD(Offset, u32, 8, 19)
    NVN_STATE_FIELD(StreamIndex, u32, 27, 5)

    [[nodiscard]] static constexpr u32 Defaults() {
        return 0;
    }
};

inline constexpr u32 VERTEX_STREAM_STATE_SIZE = 8;
inline constexpr u32 VERTEX_STREAM_STATE_STRIDE_OFFSET = 0;
inline constexpr u32 VERTEX_STREAM_STATE_DIVISOR_OFFSET = 4;

#undef NVN_STATE_FIELD

}
