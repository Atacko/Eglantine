// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include <algorithm>
#include <array>

#include "common/boot_counter.h"
#include "common/logging.h"
#include "core/hle/nvn/hle_call.h"
#include "video_core/nvn/state_layouts.h"

namespace Core::NvnHle::Hle {
namespace {

using namespace VideoCommon::Nvn;

constexpr u32 Return = 0xD65F03C0;
constexpr u32 Load32 = 0xB9400009;
constexpr u32 Store32 = 0xB9000009;
constexpr u32 Load64 = 0xF9400009;
constexpr u32 Store64 = 0xF9000009;

constexpr u32 InsertField(u32 source, u32 shift, u32 width) {
    return 0xB3400009u | ((-shift & 63u) << 16) | ((width - 1) << 10) | (source << 5);
}

constexpr std::array<u32, 4> SetField32(u32 shift, u32 width) {
    return {Load32, InsertField(1, shift, width), Store32, Return};
}

constexpr std::array<u32, 8> SetEnable64(u32 shift) {
    return {
        Load64,
        0x72001C3F,
        0x1A9F07EA,
        InsertField(10, shift, 1),
        Store64,
        Return,
        Thunk::Brk0,
        Thunk::Brk0,
    };
}

template <typename State>
constexpr auto DefaultState() {
    constexpr u64 value = State::Defaults();
    std::array<u32, State::SIZE == 4 ? 4 : 8> code{};
    code.fill(Thunk::Brk0);
    size_t n = 0;
    for (u32 i = 0; i < State::SIZE / 2; ++i) {
        const u32 part = static_cast<u32>((value >> (16 * i)) & 0xFFFFu);
        if (i == 0 || part) {
            code[n++] = (i == 0 ? 0xD2800009u : 0xF2800009u) | (i << 21) | (part << 5);
        }
    }
    code[n++] = State::SIZE == 4 ? Store32 : Store64;
    code[n] = Return;
    return code;
}

constexpr auto BlendDefaultsCode = DefaultState<BlendState>();
constexpr auto ColorDefaultsCode = DefaultState<ColorState>();
constexpr auto LogicOpCode = SetField32(ColorState::LogicOp_SHIFT, ColorState::LogicOp_WIDTH);

constexpr std::array<u32, 4> BlendTargetCode{
    Load64, InsertField(1, BlendState::TargetIndex_SHIFT, BlendState::TargetIndex_WIDTH),
    Store64, Return,
};

constexpr std::array<u32, 8> BlendFuncCode{
    Load64,
    InsertField(1, BlendState::SrcRgbFunc_SHIFT, BlendState::SrcRgbFunc_WIDTH),
    InsertField(2, BlendState::DstRgbFunc_SHIFT, BlendState::DstRgbFunc_WIDTH),
    InsertField(3, BlendState::SrcAlphaFunc_SHIFT, BlendState::SrcAlphaFunc_WIDTH),
    InsertField(4, BlendState::DstAlphaFunc_SHIFT, BlendState::DstAlphaFunc_WIDTH),
    Store64, Return, Thunk::Brk0,
};

constexpr std::array<u32, 8> BlendEquationCode{
    Load64,
    InsertField(1, BlendState::RgbEquation_SHIFT, BlendState::RgbEquation_WIDTH),
    InsertField(2, BlendState::AlphaEquation_SHIFT, BlendState::AlphaEquation_WIDTH),
    Store64, Return, Thunk::Brk0, Thunk::Brk0, Thunk::Brk0,
};

constexpr auto CullFaceCode =
    SetField32(PolygonState::CullFace_SHIFT, PolygonState::CullFace_WIDTH);
constexpr auto FrontFaceCode =
    SetField32(PolygonState::FrontFace_SHIFT, PolygonState::FrontFace_WIDTH);
constexpr auto PolygonModeCode =
    SetField32(PolygonState::PolygonMode_SHIFT, PolygonState::PolygonMode_WIDTH);
constexpr auto OffsetEnablesCode =
    SetField32(PolygonState::OffsetEnables_SHIFT, PolygonState::OffsetEnables_WIDTH);

using Depth = DepthStencilState;
constexpr auto DepthTestCode = SetEnable64(Depth::DepthTestEnable_SHIFT);
constexpr auto DepthWriteCode = SetEnable64(Depth::DepthWriteEnable_SHIFT);
constexpr auto StencilTestCode = SetEnable64(Depth::StencilTestEnable_SHIFT);
constexpr std::array<u32, 4> DepthFuncCode{
    Load64, InsertField(1, Depth::DepthFunc_SHIFT, Depth::DepthFunc_WIDTH), Store64, Return,
};

constexpr std::array<u32, 8> StencilFuncCode{
    Load64,
    0x36000041,
    InsertField(2, Depth::FrontStencilFunc_SHIFT, Depth::FrontStencilFunc_WIDTH),
    0x36080041,
    InsertField(2, Depth::BackStencilFunc_SHIFT, Depth::BackStencilFunc_WIDTH),
    Store64, Return, Thunk::Brk0,
};
constexpr std::array<u32, 12> StencilOpCode{
    Load64,
    0x36000081,
    InsertField(2, Depth::FrontFailOp_SHIFT, Depth::FrontFailOp_WIDTH),
    InsertField(3, Depth::FrontDepthFailOp_SHIFT, Depth::FrontDepthFailOp_WIDTH),
    InsertField(4, Depth::FrontDepthPassOp_SHIFT, Depth::FrontDepthPassOp_WIDTH),
    0x36080081,
    InsertField(2, Depth::BackFailOp_SHIFT, Depth::BackFailOp_WIDTH),
    InsertField(3, Depth::BackDepthFailOp_SHIFT, Depth::BackDepthFailOp_WIDTH),
    InsertField(4, Depth::BackDepthPassOp_SHIFT, Depth::BackDepthPassOp_WIDTH),
    Store64, Return, Thunk::Brk0,
};

constexpr std::array<u32, 12> BlendEnableCode{
    0x7100203F,
    0x54000122,
    0xB9400009,
    0x5280002A,
    0x1AC1214A,
    0x72001C5F,
    0x2A0A012B,
    0x0A2A0129,
    0x1A891169,
    0xB9000009,
    0xD65F03C0,
    Thunk::Brk0,
};

constexpr std::array<u32, 20> ChannelMaskCode{
    0xB9400009,
    0x531E742A,
    0x72001CBF,
    0x1A9F07EB,
    0x72001C9F,
    0x1A9F07EC,
    0x2A0B058B,
    0x72001C7F,
    0x1A9F07EC,
    0x2A0B058B,
    0x72001C5F,
    0x1A9F07EC,
    0x2A0B058B,
    0x1ACA2D29,
    0x33000D69,
    0x4B0A03EA,
    0x1ACA2D29,
    0xB9000009,
    0xD65F03C0,
    Thunk::Brk0,
};

void LogOnce(Common::BootCounter& logged, const char* what) {
    if (logged.First()) {
        LOG_WARNING(Core, "[nvn] {}", what);
    }
}

template <typename Word, typename Fn>
void Modify(Call& c, u64 va, Fn&& fn) {
    c.Store<Word>(va, fn(c.Load<Word>(va)));
}


void nvnBlendStateSetDefaults(Call& c) {
    c.Store<u64>(c.args.NextPointer(), BlendState::Defaults());
}

void nvnBlendStateSetBlendTarget(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 target = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) { return BlendState::WithTargetIndex(w, target); });
}

void nvnBlendStateSetBlendFunc(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 src_rgb = c.args.NextU32();
    const u32 dst_rgb = c.args.NextU32();
    const u32 src_alpha = c.args.NextU32();
    const u32 dst_alpha = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) {
        w = BlendState::WithSrcRgbFunc(w, src_rgb);
        w = BlendState::WithDstRgbFunc(w, dst_rgb);
        w = BlendState::WithSrcAlphaFunc(w, src_alpha);
        return BlendState::WithDstAlphaFunc(w, dst_alpha);
    });
}

void nvnBlendStateSetBlendEquation(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 rgb = c.args.NextU32();
    const u32 alpha = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) {
        return BlendState::WithAlphaEquation(BlendState::WithRgbEquation(w, rgb), alpha);
    });
}

void nvnBlendStateSetAdvancedMode(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 mode = BlendState::SanitizeAdvancedMode(c.args.NextU32());
    Modify<u64>(c, state, [&](u64 w) { return BlendState::WithAdvancedMode(w, mode); });
}

void nvnBlendStateSetAdvancedPremultipliedSrc(Call& c) {
    const u64 state = c.args.NextPointer();
    const bool premultiplied = c.args.NextBool();
    Modify<u64>(c, state, [&](u64 w) {
        return BlendState::WithAdvancedNotPremultiplied(w, premultiplied ? 0 : 1);
    });
}

void nvnBlendStateSetAdvancedOverlap(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 overlap = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) { return BlendState::WithAdvancedOverlap(w, overlap); });
}

void nvnBlendStateSetAdvancedNormalizedDst(Call& c) {
    const u64 state = c.args.NextPointer();
    const bool normalized = c.args.NextBool();
    Modify<u64>(c, state, [&](u64 w) {
        return BlendState::WithAdvancedNotNormalizedDst(w, normalized ? 0 : 1);
    });
}

void nvnBlendStateGetBlendTarget(Call& c) {
    c.ret.SetU32(BlendState::TargetIndex(c.Load<u64>(c.args.NextPointer())));
}

void nvnBlendStateGetBlendFunc(Call& c) {
    const u64 state = c.args.NextPointer();
    const u64 src_rgb = c.args.NextPointer();
    const u64 dst_rgb = c.args.NextPointer();
    const u64 src_alpha = c.args.NextPointer();
    const u64 dst_alpha = c.args.NextPointer();
    const u64 w = c.Load<u64>(state);
    if (src_rgb != 0) {
        c.Store<u32>(src_rgb, BlendState::SrcRgbFunc(w));
    }
    if (dst_rgb != 0) {
        c.Store<u32>(dst_rgb, BlendState::DstRgbFunc(w));
    }
    if (src_alpha != 0) {
        c.Store<u32>(src_alpha, BlendState::SrcAlphaFunc(w));
    }
    if (dst_alpha != 0) {
        c.Store<u32>(dst_alpha, BlendState::DstAlphaFunc(w));
    }
}

void nvnBlendStateGetBlendEquation(Call& c) {
    const u64 state = c.args.NextPointer();
    const u64 rgb = c.args.NextPointer();
    const u64 alpha = c.args.NextPointer();
    const u64 w = c.Load<u64>(state);
    if (rgb != 0) {
        c.Store<u32>(rgb, BlendState::RgbEquation(w));
    }
    if (alpha != 0) {
        c.Store<u32>(alpha, BlendState::AlphaEquation(w));
    }
}

void nvnBlendStateGetAdvancedMode(Call& c) {
    c.ret.SetU32(BlendState::AdvancedMode(c.Load<u64>(c.args.NextPointer())));
}

void nvnBlendStateGetAdvancedOverlap(Call& c) {
    c.ret.SetU32(BlendState::AdvancedOverlap(c.Load<u64>(c.args.NextPointer())));
}

void nvnBlendStateGetAdvancedPremultipliedSrc(Call& c) {
    c.ret.SetBool(BlendState::AdvancedNotPremultiplied(c.Load<u64>(c.args.NextPointer())) == 0);
}

void nvnBlendStateGetAdvancedNormalizedDst(Call& c) {
    c.ret.SetBool(BlendState::AdvancedNotNormalizedDst(c.Load<u64>(c.args.NextPointer())) == 0);
}


void nvnColorStateSetDefaults(Call& c) {
    c.Store<u32>(c.args.NextPointer(), ColorState::Defaults());
}

void nvnColorStateSetBlendEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    const s32 target = c.args.NextS32();
    const bool enable = c.args.NextBool();
    if (target < 0 || target >= static_cast<s32>(ColorState::TARGETS)) {
        return;
    }
    Modify<u32>(c, state, [&](u32 w) { return ColorState::WithBlendEnabled(w, target, enable); });
}

void nvnColorStateSetLogicOp(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 op = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return ColorState::WithLogicOp(w, op); });
}

void nvnColorStateSetAlphaTest(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 func = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return ColorState::WithAlphaFunc(w, func); });
}

void nvnColorStateGetBlendEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    const s32 target = c.args.NextS32();
    c.ret.SetBool(ColorState::BlendEnabled(c.Load<u32>(state), target));
}

void nvnColorStateGetLogicOp(Call& c) {
    c.ret.SetU32(ColorState::LogicOp(c.Load<u32>(c.args.NextPointer())));
}

void nvnColorStateGetAlphaTest(Call& c) {
    c.ret.SetU32(ColorState::AlphaFunc(c.Load<u32>(c.args.NextPointer())));
}


void nvnChannelMaskStateSetDefaults(Call& c) {
    c.Store<u32>(c.args.NextPointer(), ChannelMaskState::Defaults());
}

void nvnChannelMaskStateSetChannelMask(Call& c) {
    const u64 state = c.args.NextPointer();
    const s32 target =
        static_cast<s32>(static_cast<u32>(c.args.NextS32()) % ChannelMaskState::TARGETS);
    const bool r = c.args.NextBool();
    const bool g = c.args.NextBool();
    const bool b = c.args.NextBool();
    const bool a = c.args.NextBool();
    const u32 nibble = ChannelMaskState::PackChannels(r, g, b, a);
    Modify<u32>(c, state,
                [&](u32 w) { return ChannelMaskState::WithChannels(w, target, nibble); });
}

void nvnChannelMaskStateGetChannelMask(Call& c) {
    const u64 state = c.args.NextPointer();
    const s32 target = c.args.NextS32();
    const u64 r = c.args.NextPointer();
    const u64 g = c.args.NextPointer();
    const u64 b = c.args.NextPointer();
    const u64 a = c.args.NextPointer();
    const u32 nibble = ChannelMaskState::Channels(c.Load<u32>(state), target);
    if (r != 0) {
        c.Store<u8>(r, (nibble & 1) != 0);
    }
    if (g != 0) {
        c.Store<u8>(g, (nibble & 2) != 0);
    }
    if (b != 0) {
        c.Store<u8>(b, (nibble & 4) != 0);
    }
    if (a != 0) {
        c.Store<u8>(a, (nibble & 8) != 0);
    }
}


void StoreMultisampleByte(Call& c, u64 state, u32 offset, u8 value) {
    c.Store<u8>(state + offset, value);
}

u8 LoadMultisampleByte(Call& c, u64 state, u32 offset) {
    return c.Load<u8>(state + offset);
}

void nvnMultisampleStateSetDefaults(Call& c) {
    const u64 state = c.args.NextPointer();
    u8 bytes[MultisampleState::DEFAULTS_SIZE]{};
    bytes[MultisampleState::OFFSET_ENABLE] = 1;
    bytes[MultisampleState::OFFSET_ALPHA_TO_COVERAGE_DITHER] = 1;
    c.mem.Write(state, bytes, sizeof(bytes));
}

void nvnMultisampleStateSetMultisampleEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_ENABLE, c.args.NextBool());
}

void nvnMultisampleStateSetSamples(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLES,
                         static_cast<u8>(c.args.NextU32()));
}

void nvnMultisampleStateSetAlphaToCoverageEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_ALPHA_TO_COVERAGE, c.args.NextBool());
}

void nvnMultisampleStateSetAlphaToCoverageDither(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_ALPHA_TO_COVERAGE_DITHER,
                         c.args.NextBool());
}

void nvnMultisampleStateSetRasterSamples(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_RASTER_SAMPLES,
                         static_cast<u8>(c.args.NextU32()));
}

void nvnMultisampleStateSetCoverageModulationMode(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_MODULATION_MODE,
                         static_cast<u8>(c.args.NextU32()));
}

void nvnMultisampleStateSetCoverageToColorEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TO_COLOR_ENABLE,
                         c.args.NextBool());
}

void nvnMultisampleStateSetCoverageToColorOutput(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TO_COLOR_OUTPUT,
                         static_cast<u8>(c.args.NextU32()));
}

void nvnMultisampleStateSetSampleLocationsEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLE_LOCATIONS_ENABLE,
                         c.args.NextBool());
}

void nvnMultisampleStateSetSampleLocationsGridEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLE_LOCATIONS_GRID_ENABLE,
                         c.args.NextBool());
}

void nvnMultisampleStateSetCoverageTruncationEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    StoreMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TRUNCATION_ENABLE,
                         c.args.NextBool());
}

void nvnMultisampleStateSetSampleLocations(Call& c) {
    static Common::BootCounter logged;
    static_cast<void>(c.args.NextPointer());
    LogOnce(logged, "nvnMultisampleStateSetSampleLocations: programmable sample locations are "
                    "ignored");
}

void nvnMultisampleStateGetMultisampleEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(LoadMultisampleByte(c, state, MultisampleState::OFFSET_ENABLE) != 0);
}

void nvnMultisampleStateGetSamples(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU32(LoadMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLES));
}

void nvnMultisampleStateGetAlphaToCoverageEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(LoadMultisampleByte(c, state, MultisampleState::OFFSET_ALPHA_TO_COVERAGE) != 0);
}

void nvnMultisampleStateGetAlphaToCoverageDither(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(LoadMultisampleByte(c, state, MultisampleState::OFFSET_ALPHA_TO_COVERAGE_DITHER) !=
                  0);
}

void nvnMultisampleStateGetRasterSamples(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU32(LoadMultisampleByte(c, state, MultisampleState::OFFSET_RASTER_SAMPLES));
}

void nvnMultisampleStateGetCoverageModulationMode(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU32(LoadMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_MODULATION_MODE));
}

void nvnMultisampleStateGetCoverageToColorEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(
        LoadMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TO_COLOR_ENABLE) != 0);
}

void nvnMultisampleStateGetCoverageToColorOutput(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU32(LoadMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TO_COLOR_OUTPUT));
}

void nvnMultisampleStateGetSampleLocationsEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(LoadMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLE_LOCATIONS_ENABLE) !=
                  0);
}

void nvnMultisampleStateGetSampleLocationsGridEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(
        LoadMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLE_LOCATIONS_GRID_ENABLE) != 0);
}

void nvnMultisampleStateGetCoverageTruncationEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetBool(
        LoadMultisampleByte(c, state, MultisampleState::OFFSET_COVERAGE_TRUNCATION_ENABLE) != 0);
}

void nvnMultisampleStateGetSampleLocationsGrid(Call& c) {
    const u64 state = c.args.NextPointer();
    const u64 width = c.args.NextPointer();
    const u64 height = c.args.NextPointer();
    const u8 samples = std::max(LoadMultisampleByte(c, state, MultisampleState::OFFSET_SAMPLES),
                                LoadMultisampleByte(c, state, MultisampleState::OFFSET_RASTER_SAMPLES));
    if (width != 0) {
        c.Store<s32>(width, samples <= 1 ? 4 : samples <= 4 ? 2 : 1);
    }
    if (height != 0) {
        c.Store<s32>(height, samples <= 2 ? 4 : samples <= 8 ? 2 : 1);
    }
}

void nvnMultisampleStateGetSampleLocations(Call& c) {
    static Common::BootCounter logged;
    LogOnce(logged, "nvnMultisampleStateGetSampleLocations: no prototype, nothing returned");
    static_cast<void>(c);
}


void nvnPolygonStateSetDefaults(Call& c) {
    c.Store<u32>(c.args.NextPointer(), PolygonState::Defaults());
}

void nvnPolygonStateSetCullFace(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return PolygonState::WithCullFace(w, face); });
}

void nvnPolygonStateSetFrontFace(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return PolygonState::WithFrontFace(w, face); });
}

void nvnPolygonStateSetPolygonMode(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 mode = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return PolygonState::WithPolygonMode(w, mode); });
}

void nvnPolygonStateSetPolygonOffsetEnables(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 enables = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return PolygonState::WithOffsetEnables(w, enables); });
}

void nvnPolygonStateGetCullFace(Call& c) {
    c.ret.SetU32(PolygonState::CullFace(c.Load<u32>(c.args.NextPointer())));
}

void nvnPolygonStateGetFrontFace(Call& c) {
    c.ret.SetU32(PolygonState::FrontFace(c.Load<u32>(c.args.NextPointer())));
}

void nvnPolygonStateGetPolygonMode(Call& c) {
    c.ret.SetU32(PolygonState::PolygonMode(c.Load<u32>(c.args.NextPointer())));
}

void nvnPolygonStateGetPolygonOffsetEnables(Call& c) {
    c.ret.SetU32(PolygonState::OffsetEnables(c.Load<u32>(c.args.NextPointer())));
}


void nvnDepthStencilStateSetDefaults(Call& c) {
    c.Store<u64>(c.args.NextPointer(), DepthStencilState::Defaults());
}

void nvnDepthStencilStateSetDepthTestEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    const bool enable = c.args.NextBool();
    Modify<u64>(c, state, [&](u64 w) { return DepthStencilState::WithDepthTestEnable(w, enable); });
}

void nvnDepthStencilStateSetDepthWriteEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    const bool enable = c.args.NextBool();
    Modify<u64>(c, state,
                [&](u64 w) { return DepthStencilState::WithDepthWriteEnable(w, enable); });
}

void nvnDepthStencilStateSetDepthFunc(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 func = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) { return DepthStencilState::WithDepthFunc(w, func); });
}

void nvnDepthStencilStateSetStencilTestEnable(Call& c) {
    const u64 state = c.args.NextPointer();
    const bool enable = c.args.NextBool();
    Modify<u64>(c, state,
                [&](u64 w) { return DepthStencilState::WithStencilTestEnable(w, enable); });
}

void nvnDepthStencilStateSetStencilFunc(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    const u32 func = c.args.NextU32();
    Modify<u64>(c, state,
                [&](u64 w) { return DepthStencilState::WithStencilFunc(w, face, func); });
}

void nvnDepthStencilStateSetStencilOp(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    const u32 fail = c.args.NextU32();
    const u32 depth_fail = c.args.NextU32();
    const u32 depth_pass = c.args.NextU32();
    Modify<u64>(c, state, [&](u64 w) {
        return DepthStencilState::WithStencilOps(w, face, fail, depth_fail, depth_pass);
    });
}

void nvnDepthStencilStateGetDepthTestEnable(Call& c) {
    c.ret.SetBool(DepthStencilState::DepthTestEnable(c.Load<u64>(c.args.NextPointer())) != 0);
}

void nvnDepthStencilStateGetDepthWriteEnable(Call& c) {
    c.ret.SetBool(DepthStencilState::DepthWriteEnable(c.Load<u64>(c.args.NextPointer())) != 0);
}

void nvnDepthStencilStateGetDepthFunc(Call& c) {
    c.ret.SetU32(DepthStencilState::DepthFunc(c.Load<u64>(c.args.NextPointer())));
}

void nvnDepthStencilStateGetStencilTestEnable(Call& c) {
    c.ret.SetBool(DepthStencilState::StencilTestEnable(c.Load<u64>(c.args.NextPointer())) != 0);
}

void nvnDepthStencilStateGetStencilFunc(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    c.ret.SetU32(DepthStencilState::StencilFunc(c.Load<u64>(state),
                                                DepthStencilState::ReadsBackFace(face)));
}

void nvnDepthStencilStateGetStencilOp(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 face = c.args.NextU32();
    const u64 fail = c.args.NextPointer();
    const u64 depth_fail = c.args.NextPointer();
    const u64 depth_pass = c.args.NextPointer();
    const u64 w = c.Load<u64>(state);
    const bool back = DepthStencilState::ReadsBackFace(face);
    if (fail != 0) {
        c.Store<u32>(fail, DepthStencilState::FailOp(w, back));
    }
    if (depth_fail != 0) {
        c.Store<u32>(depth_fail, DepthStencilState::DepthFailOp(w, back));
    }
    if (depth_pass != 0) {
        c.Store<u32>(depth_pass, DepthStencilState::DepthPassOp(w, back));
    }
}


void nvnVertexAttribStateSetDefaults(Call& c) {
    c.Store<u32>(c.args.NextPointer(), VertexAttribState::Defaults());
}

void nvnVertexAttribStateSetFormat(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 format = c.args.NextU32();
    const s64 offset = c.args.NextS64();
    if (offset < 0 || offset > static_cast<s64>(VertexAttribState::MAX_OFFSET)) {
        static Common::BootCounter logged;
        LogOnce(logged, "vertex attribute offset exceeds the packed 19-bit range, truncated");
    }
    Modify<u32>(c, state, [&](u32 w) {
        return VertexAttribState::WithOffset(VertexAttribState::WithFormat(w, format),
                                             static_cast<u64>(offset));
    });
}

void nvnVertexAttribStateSetStreamIndex(Call& c) {
    const u64 state = c.args.NextPointer();
    const u32 stream = c.args.NextU32();
    Modify<u32>(c, state, [&](u32 w) { return VertexAttribState::WithStreamIndex(w, stream); });
}

void nvnVertexAttribStateGetFormat(Call& c) {
    const u64 state = c.args.NextPointer();
    const u64 format = c.args.NextPointer();
    const u64 offset = c.args.NextPointer();
    const u32 w = c.Load<u32>(state);
    if (format != 0) {
        c.Store<u32>(format, VertexAttribState::Format(w));
    }
    if (offset != 0) {
        c.Store<s64>(offset, static_cast<s64>(VertexAttribState::Offset(w)));
    }
}

void nvnVertexAttribStateGetStreamIndex(Call& c) {
    c.ret.SetU32(VertexAttribState::StreamIndex(c.Load<u32>(c.args.NextPointer())));
}

void nvnVertexStreamStateSetDefaults(Call& c) {
    c.Store<u64>(c.args.NextPointer(), 0);
}

void nvnVertexStreamStateSetStride(Call& c) {
    const u64 state = c.args.NextPointer();
    c.Store<u32>(state + VERTEX_STREAM_STATE_STRIDE_OFFSET, static_cast<u32>(c.args.NextU64()));
}

void nvnVertexStreamStateSetDivisor(Call& c) {
    const u64 state = c.args.NextPointer();
    c.Store<u32>(state + VERTEX_STREAM_STATE_DIVISOR_OFFSET, c.args.NextU32());
}

void nvnVertexStreamStateGetStride(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU64(c.Load<u32>(state + VERTEX_STREAM_STATE_STRIDE_OFFSET));
}

void nvnVertexStreamStateGetDivisor(Call& c) {
    const u64 state = c.args.NextPointer();
    c.ret.SetU32(c.Load<u32>(state + VERTEX_STREAM_STATE_DIVISOR_OFFSET));
}

}

void RegisterStateFunctions(Registry& registry) {
    registry.AddGuest<&nvnBlendStateSetDefaults, BlendDefaultsCode>(
        "nvnBlendStateSetDefaults");
    registry.AddGuest<&nvnBlendStateSetBlendTarget, BlendTargetCode>(
        "nvnBlendStateSetBlendTarget");
    registry.AddGuest<&nvnBlendStateSetBlendFunc, BlendFuncCode>(
        "nvnBlendStateSetBlendFunc");
    registry.AddGuest<&nvnBlendStateSetBlendEquation, BlendEquationCode>(
        "nvnBlendStateSetBlendEquation");
    NVN_HLE(registry, nvnBlendStateSetAdvancedMode);
    NVN_HLE(registry, nvnBlendStateSetAdvancedOverlap);
    NVN_HLE(registry, nvnBlendStateSetAdvancedPremultipliedSrc);
    NVN_HLE(registry, nvnBlendStateSetAdvancedNormalizedDst);
    NVN_HLE(registry, nvnBlendStateGetBlendTarget);
    NVN_HLE(registry, nvnBlendStateGetBlendFunc);
    NVN_HLE(registry, nvnBlendStateGetBlendEquation);
    NVN_HLE(registry, nvnBlendStateGetAdvancedMode);
    NVN_HLE(registry, nvnBlendStateGetAdvancedOverlap);
    NVN_HLE(registry, nvnBlendStateGetAdvancedPremultipliedSrc);
    NVN_HLE(registry, nvnBlendStateGetAdvancedNormalizedDst);

    registry.AddGuest<&nvnColorStateSetDefaults, ColorDefaultsCode>(
        "nvnColorStateSetDefaults");
    registry.AddGuest<&nvnColorStateSetBlendEnable, BlendEnableCode>(
        "nvnColorStateSetBlendEnable");
    registry.AddGuest<&nvnColorStateSetLogicOp, LogicOpCode>(
        "nvnColorStateSetLogicOp");
    NVN_HLE(registry, nvnColorStateSetAlphaTest);
    NVN_HLE(registry, nvnColorStateGetBlendEnable);
    NVN_HLE(registry, nvnColorStateGetLogicOp);
    NVN_HLE(registry, nvnColorStateGetAlphaTest);

    NVN_HLE(registry, nvnChannelMaskStateSetDefaults);
    registry.AddGuest<&nvnChannelMaskStateSetChannelMask, ChannelMaskCode>(
        "nvnChannelMaskStateSetChannelMask");
    NVN_HLE(registry, nvnChannelMaskStateGetChannelMask);

    NVN_HLE(registry, nvnMultisampleStateSetDefaults);
    NVN_HLE(registry, nvnMultisampleStateSetMultisampleEnable);
    NVN_HLE(registry, nvnMultisampleStateSetSamples);
    NVN_HLE(registry, nvnMultisampleStateSetAlphaToCoverageEnable);
    NVN_HLE(registry, nvnMultisampleStateSetAlphaToCoverageDither);
    NVN_HLE(registry, nvnMultisampleStateSetRasterSamples);
    NVN_HLE(registry, nvnMultisampleStateSetCoverageModulationMode);
    NVN_HLE(registry, nvnMultisampleStateSetCoverageToColorEnable);
    NVN_HLE(registry, nvnMultisampleStateSetCoverageToColorOutput);
    NVN_HLE(registry, nvnMultisampleStateSetSampleLocationsEnable);
    NVN_HLE(registry, nvnMultisampleStateSetSampleLocationsGridEnable);
    NVN_HLE(registry, nvnMultisampleStateSetSampleLocations);
    NVN_HLE(registry, nvnMultisampleStateSetCoverageTruncationEnable);
    NVN_HLE(registry, nvnMultisampleStateGetMultisampleEnable);
    NVN_HLE(registry, nvnMultisampleStateGetSamples);
    NVN_HLE(registry, nvnMultisampleStateGetAlphaToCoverageEnable);
    NVN_HLE(registry, nvnMultisampleStateGetAlphaToCoverageDither);
    NVN_HLE(registry, nvnMultisampleStateGetRasterSamples);
    NVN_HLE(registry, nvnMultisampleStateGetCoverageModulationMode);
    NVN_HLE(registry, nvnMultisampleStateGetCoverageToColorEnable);
    NVN_HLE(registry, nvnMultisampleStateGetCoverageToColorOutput);
    NVN_HLE(registry, nvnMultisampleStateGetSampleLocationsEnable);
    NVN_HLE(registry, nvnMultisampleStateGetSampleLocationsGridEnable);
    NVN_HLE(registry, nvnMultisampleStateGetSampleLocationsGrid);
    NVN_HLE(registry, nvnMultisampleStateGetSampleLocations);
    NVN_HLE(registry, nvnMultisampleStateGetCoverageTruncationEnable);

    NVN_HLE(registry, nvnPolygonStateSetDefaults);
    registry.AddGuest<&nvnPolygonStateSetCullFace, CullFaceCode>(
        "nvnPolygonStateSetCullFace");
    registry.AddGuest<&nvnPolygonStateSetFrontFace, FrontFaceCode>(
        "nvnPolygonStateSetFrontFace");
    registry.AddGuest<&nvnPolygonStateSetPolygonMode, PolygonModeCode>(
        "nvnPolygonStateSetPolygonMode");
    registry.AddGuest<&nvnPolygonStateSetPolygonOffsetEnables, OffsetEnablesCode>(
        "nvnPolygonStateSetPolygonOffsetEnables");
    NVN_HLE(registry, nvnPolygonStateGetCullFace);
    NVN_HLE(registry, nvnPolygonStateGetFrontFace);
    NVN_HLE(registry, nvnPolygonStateGetPolygonMode);
    NVN_HLE(registry, nvnPolygonStateGetPolygonOffsetEnables);

    NVN_HLE(registry, nvnDepthStencilStateSetDefaults);
    registry.AddGuest<&nvnDepthStencilStateSetDepthTestEnable, DepthTestCode>(
        "nvnDepthStencilStateSetDepthTestEnable");
    registry.AddGuest<&nvnDepthStencilStateSetDepthWriteEnable, DepthWriteCode>(
        "nvnDepthStencilStateSetDepthWriteEnable");
    registry.AddGuest<&nvnDepthStencilStateSetDepthFunc, DepthFuncCode>(
        "nvnDepthStencilStateSetDepthFunc");
    registry.AddGuest<&nvnDepthStencilStateSetStencilTestEnable, StencilTestCode>(
        "nvnDepthStencilStateSetStencilTestEnable");
    registry.AddGuest<&nvnDepthStencilStateSetStencilFunc, StencilFuncCode>(
        "nvnDepthStencilStateSetStencilFunc");
    registry.AddGuest<&nvnDepthStencilStateSetStencilOp, StencilOpCode>(
        "nvnDepthStencilStateSetStencilOp");
    NVN_HLE(registry, nvnDepthStencilStateGetDepthTestEnable);
    NVN_HLE(registry, nvnDepthStencilStateGetDepthWriteEnable);
    NVN_HLE(registry, nvnDepthStencilStateGetDepthFunc);
    NVN_HLE(registry, nvnDepthStencilStateGetStencilTestEnable);
    NVN_HLE(registry, nvnDepthStencilStateGetStencilFunc);
    NVN_HLE(registry, nvnDepthStencilStateGetStencilOp);

    NVN_HLE(registry, nvnVertexAttribStateSetDefaults);
    NVN_HLE(registry, nvnVertexAttribStateSetFormat);
    NVN_HLE(registry, nvnVertexAttribStateSetStreamIndex);
    NVN_HLE(registry, nvnVertexAttribStateGetFormat);
    NVN_HLE(registry, nvnVertexAttribStateGetStreamIndex);

    NVN_HLE(registry, nvnVertexStreamStateSetDefaults);
    NVN_HLE(registry, nvnVertexStreamStateSetStride);
    NVN_HLE(registry, nvnVertexStreamStateSetDivisor);
    NVN_HLE(registry, nvnVertexStreamStateGetStride);
    NVN_HLE(registry, nvnVertexStreamStateGetDivisor);
}

}
