// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <optional>

#include "core/hle/nvn/hle_call.h"
#include "video_core/nvn/sink.h"

namespace Core::NvnHle::Hle {
namespace {

using ::VideoCommon::Nvn::SamplerDesc;

enum class BorderType : u32 { Float, Signed, Unsigned };

struct GuestSamplerParams {
    u8 min_filter;
    u8 mag_filter;
    u8 wrap_s;
    u8 wrap_t;
    u8 wrap_r;
    u8 compare_mode;
    u8 compare_func;
    u8 reduction;
    f32 lod_min;
    f32 lod_max;
    f32 lod_bias;
    f32 max_anisotropy;
    std::array<u32, 4> border;
};
static_assert(sizeof(GuestSamplerParams) == 40);

struct GuestSamplerBuilder {
    u64 device;
    GuestSamplerParams params;
    f32 lod_snap;
    BorderType border_type;
};
static_assert(sizeof(GuestSamplerBuilder) == 0x38);

constexpr u64 SbDevice = offsetof(GuestSamplerBuilder, device);
constexpr u64 SbParams = offsetof(GuestSamplerBuilder, params);
constexpr u64 SbFilters = SbParams + offsetof(GuestSamplerParams, min_filter);
constexpr u64 SbWrap = SbParams + offsetof(GuestSamplerParams, wrap_s);
constexpr u64 SbCompare = SbParams + offsetof(GuestSamplerParams, compare_mode);
constexpr u64 SbReduction = SbParams + offsetof(GuestSamplerParams, reduction);
constexpr u64 SbLodClamp = SbParams + offsetof(GuestSamplerParams, lod_min);
constexpr u64 SbLodBias = SbParams + offsetof(GuestSamplerParams, lod_bias);
constexpr u64 SbAnisotropy = SbParams + offsetof(GuestSamplerParams, max_anisotropy);
constexpr u64 SbBorder = SbParams + offsetof(GuestSamplerParams, border);
constexpr u64 SbLodSnap = offsetof(GuestSamplerBuilder, lod_snap);
constexpr u64 SbBorderType = offsetof(GuestSamplerBuilder, border_type);

constexpr u8 MIN_FILTER_LINEAR = 1;
constexpr u8 MAG_FILTER_LINEAR = 1;
constexpr u8 WRAP_MODE_REPEAT = 1;
constexpr u8 COMPARE_FUNC_LESS = 2;

SamplerDesc ToDesc(const GuestSamplerBuilder& builder) {
    const GuestSamplerParams& p = builder.params;
    SamplerDesc desc{};
    desc.min_filter = p.min_filter;
    desc.mag_filter = p.mag_filter;
    desc.wrap_s = p.wrap_s;
    desc.wrap_t = p.wrap_t;
    desc.wrap_r = p.wrap_r;
    desc.compare_mode = p.compare_mode;
    desc.compare_func = p.compare_func;
    desc.reduction = p.reduction;
    desc.lod_min = p.lod_min;
    desc.lod_max = p.lod_max;
    desc.lod_bias = p.lod_bias;
    desc.max_anisotropy = p.max_anisotropy;
    desc.lod_snap = builder.lod_snap;
    desc.border_words = p.border;
    for (size_t i = 0; i < p.border.size(); ++i) {
        switch (builder.border_type) {
        case BorderType::Signed:
            desc.border[i] = static_cast<f32>(std::bit_cast<s32>(p.border[i]));
            break;
        case BorderType::Unsigned:
            desc.border[i] = static_cast<f32>(p.border[i]);
            break;
        default:
            desc.border[i] = std::bit_cast<f32>(p.border[i]);
            break;
        }
    }
    return desc;
}


void nvnSamplerBuilderSetDefaults(Call& c) {
    const u64 builder = c.args.NextPointer();
    GuestSamplerBuilder defaults;
    std::memset(&defaults, 0, sizeof(defaults));
    defaults.device = c.Load<u64>(builder + SbDevice);
    GuestSamplerParams& p = defaults.params;
    p.min_filter = MIN_FILTER_LINEAR;
    p.mag_filter = MAG_FILTER_LINEAR;
    p.wrap_s = p.wrap_t = p.wrap_r = WRAP_MODE_REPEAT;
    p.compare_func = COMPARE_FUNC_LESS;
    p.lod_min = 0.0f;
    p.lod_max = 1000.0f;
    p.max_anisotropy = 1.0f;
    c.Store(builder, defaults);
}

void nvnSamplerBuilderSetDevice(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u64>(builder + SbDevice, c.args.NextPointer());
}

void nvnSamplerBuilderSetMinMagFilter(Call& c) {
    const u64 builder = c.args.NextPointer();
    const s32 min = c.args.NextS32();
    const s32 mag = c.args.NextS32();
    c.Store(builder + SbFilters, std::array<u8, 2>{static_cast<u8>(min), static_cast<u8>(mag)});
}

void nvnSamplerBuilderSetWrapMode(Call& c) {
    const u64 builder = c.args.NextPointer();
    const s32 s = c.args.NextS32();
    const s32 t = c.args.NextS32();
    const s32 r = c.args.NextS32();
    c.Store(builder + SbWrap,
            std::array<u8, 3>{static_cast<u8>(s), static_cast<u8>(t), static_cast<u8>(r)});
}

void nvnSamplerBuilderSetLodClamp(Call& c) {
    const u64 builder = c.args.NextPointer();
    const f32 lo = c.args.NextF32();
    const f32 hi = c.args.NextF32();
    c.Store(builder + SbLodClamp, std::array<f32, 2>{lo, hi});
}

void nvnSamplerBuilderSetLodBias(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<f32>(builder + SbLodBias, c.args.NextF32());
}

void nvnSamplerBuilderSetCompare(Call& c) {
    const u64 builder = c.args.NextPointer();
    const s32 mode = c.args.NextS32();
    const s32 func = c.args.NextS32();
    c.Store(builder + SbCompare, std::array<u8, 2>{static_cast<u8>(mode), static_cast<u8>(func)});
}

void SetBorderColor(Call& c, BorderType type) {
    const u64 builder = c.args.NextPointer();
    const u64 color = c.args.NextPointer();
    std::array<u32, 4> values{};
    if (c.mem.Read(color, values.data(), sizeof(values))) {
        c.Store(builder + SbBorder, values);
        c.Store(builder + SbBorderType, type);
    }
}

void nvnSamplerBuilderSetBorderColor(Call& c) {
    SetBorderColor(c, BorderType::Float);
}

void nvnSamplerBuilderSetBorderColori(Call& c) {
    SetBorderColor(c, BorderType::Signed);
}

void nvnSamplerBuilderSetBorderColorui(Call& c) {
    SetBorderColor(c, BorderType::Unsigned);
}

void nvnSamplerBuilderSetMaxAnisotropy(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<f32>(builder + SbAnisotropy, c.args.NextF32());
}

void nvnSamplerBuilderSetReductionFilter(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<u8>(builder + SbReduction, static_cast<u8>(c.args.NextS32()));
}

void nvnSamplerBuilderSetLodSnap(Call& c) {
    const u64 builder = c.args.NextPointer();
    c.Store<f32>(builder + SbLodSnap, c.args.NextF32());
}


void nvnSamplerBuilderGetDevice(Call& c) {
    c.ret.SetU64(c.Load<u64>(c.args.NextPointer() + SbDevice));
}

void nvnSamplerBuilderGetMinMagFilter(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 min = c.args.NextPointer();
    const u64 mag = c.args.NextPointer();
    const auto filters = c.Load<std::array<u8, 2>>(builder + SbFilters);
    if (min) {
        c.Store<s32>(min, filters[0]);
    }
    if (mag) {
        c.Store<s32>(mag, filters[1]);
    }
}

void nvnSamplerBuilderGetWrapMode(Call& c) {
    const u64 builder = c.args.NextPointer();
    const auto wrap = c.Load<std::array<u8, 3>>(builder + SbWrap);
    for (const u8 mode : wrap) {
        if (const u64 out = c.args.NextPointer()) {
            c.Store<s32>(out, mode);
        }
    }
}

void nvnSamplerBuilderGetLodClamp(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 lo = c.args.NextPointer();
    const u64 hi = c.args.NextPointer();
    const auto clamp = c.Load<std::array<f32, 2>>(builder + SbLodClamp);
    if (lo) {
        c.Store<f32>(lo, clamp[0]);
    }
    if (hi) {
        c.Store<f32>(hi, clamp[1]);
    }
}

void nvnSamplerBuilderGetLodBias(Call& c) {
    c.ret.SetF32(c.Load<f32>(c.args.NextPointer() + SbLodBias));
}

void nvnSamplerBuilderGetCompare(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 mode = c.args.NextPointer();
    const u64 func = c.args.NextPointer();
    const auto compare = c.Load<std::array<u8, 2>>(builder + SbCompare);
    if (mode) {
        c.Store<s32>(mode, compare[0]);
    }
    if (func) {
        c.Store<s32>(func, compare[1]);
    }
}

void nvnSamplerBuilderGetBorderColor(Call& c) {
    const u64 builder = c.args.NextPointer();
    const u64 out = c.args.NextPointer();
    c.Store(out, c.Load<std::array<u32, 4>>(builder + SbBorder));
}

void nvnSamplerBuilderGetMaxAnisotropy(Call& c) {
    c.ret.SetF32(c.Load<f32>(c.args.NextPointer() + SbAnisotropy));
}

void nvnSamplerBuilderGetReductionFilter(Call& c) {
    c.ret.SetU32(c.Load<u8>(c.args.NextPointer() + SbReduction));
}

void nvnSamplerBuilderGetLodSnap(Call& c) {
    c.ret.SetF32(c.Load<f32>(c.args.NextPointer() + SbLodSnap));
}


void nvnSamplerInitialize(Call& c) {
    const u64 sampler = c.args.NextPointer();
    const u64 builder = c.args.NextPointer();
    c.ret.SetBool(c.rec.SamplerInitialize(sampler, ToDesc(c.Load<GuestSamplerBuilder>(builder))));
}

void nvnSamplerPoolRegisterSamplerBuilder(Call& c) {
    const u64 pool = c.args.NextPointer();
    const s32 id = c.args.NextS32();
    const u64 builder = c.args.NextPointer();
    GuestSamplerBuilder params{};
    if (c.mem.Read(builder, &params, sizeof(params))) {
        c.rec.RegisterSamplerParams(pool, id, ToDesc(params));
    }
}

void nvnSamplerFinalize(Call& c) {
    c.rec.SamplerFinalize(c.args.NextPointer());
}

void nvnSamplerSetDebugLabel(Call& c) {
    static_cast<void>(c.args.NextPointer());
    static_cast<void>(c.args.NextPointer());
}


void nvnSamplerGetMinMagFilter(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    const u64 min = c.args.NextPointer();
    const u64 mag = c.args.NextPointer();
    if (min) {
        c.Store<s32>(min, desc ? desc->min_filter : 0);
    }
    if (mag) {
        c.Store<s32>(mag, desc ? desc->mag_filter : 0);
    }
}

void nvnSamplerGetWrapMode(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    const std::array<u8, 3> wrap{desc ? desc->wrap_s : u8{0}, desc ? desc->wrap_t : u8{0},
                                 desc ? desc->wrap_r : u8{0}};
    for (const u8 mode : wrap) {
        if (const u64 out = c.args.NextPointer()) {
            c.Store<s32>(out, mode);
        }
    }
}

void nvnSamplerGetLodClamp(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    const u64 lo = c.args.NextPointer();
    const u64 hi = c.args.NextPointer();
    if (lo) {
        c.Store<f32>(lo, desc ? desc->lod_min : 0.0f);
    }
    if (hi) {
        c.Store<f32>(hi, desc ? desc->lod_max : 0.0f);
    }
}

void nvnSamplerGetLodBias(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    c.ret.SetF32(desc ? desc->lod_bias : 0.0f);
}

void nvnSamplerGetCompare(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    const u64 mode = c.args.NextPointer();
    const u64 func = c.args.NextPointer();
    if (mode) {
        c.Store<s32>(mode, desc ? desc->compare_mode : 0);
    }
    if (func) {
        c.Store<s32>(func, desc ? desc->compare_func : 0);
    }
}

void nvnSamplerGetBorderColor(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    const u64 out = c.args.NextPointer();
    c.Store(out, desc ? desc->border_words : std::array<u32, 4>{});
}

void nvnSamplerGetMaxAnisotropy(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    c.ret.SetF32(desc ? desc->max_anisotropy : 0.0f);
}

void nvnSamplerGetReductionFilter(Call& c) {
    const auto desc = c.rec.GetSampler(c.args.NextPointer());
    c.ret.SetU32(desc ? desc->reduction : 0);
}

void nvnSamplerGetDebugID(Call& c) {
    c.ret.SetU64(0);
}

void nvnSamplerCompare(Call& c) {
    const auto a = c.rec.GetSampler(c.args.NextPointer());
    const auto b = c.rec.GetSampler(c.args.NextPointer());
    if (!a || !b) {
        c.ret.SetBool(false);
        return;
    }
    c.ret.SetBool(a->min_filter == b->min_filter && a->mag_filter == b->mag_filter &&
                  a->wrap_s == b->wrap_s && a->wrap_t == b->wrap_t && a->wrap_r == b->wrap_r &&
                  a->compare_mode == b->compare_mode && a->compare_func == b->compare_func &&
                  a->reduction == b->reduction && a->lod_min == b->lod_min &&
                  a->lod_max == b->lod_max && a->lod_bias == b->lod_bias &&
                  a->max_anisotropy == b->max_anisotropy && a->lod_snap == b->lod_snap &&
                  a->border_words == b->border_words &&
                  std::memcmp(a->border, b->border, sizeof(a->border)) == 0);
}

}

void RegisterSamplerFunctions(Registry& registry) {
    NVN_HLE(registry, nvnSamplerBuilderSetDevice);
    NVN_HLE(registry, nvnSamplerBuilderSetDefaults);
    NVN_HLE(registry, nvnSamplerBuilderSetMinMagFilter);
    NVN_HLE(registry, nvnSamplerBuilderSetWrapMode);
    NVN_HLE(registry, nvnSamplerBuilderSetLodClamp);
    NVN_HLE(registry, nvnSamplerBuilderSetLodBias);
    NVN_HLE(registry, nvnSamplerBuilderSetCompare);
    NVN_HLE(registry, nvnSamplerBuilderSetBorderColor);
    NVN_HLE(registry, nvnSamplerBuilderSetBorderColori);
    NVN_HLE(registry, nvnSamplerBuilderSetBorderColorui);
    NVN_HLE(registry, nvnSamplerBuilderSetMaxAnisotropy);
    NVN_HLE(registry, nvnSamplerBuilderSetReductionFilter);
    NVN_HLE(registry, nvnSamplerBuilderSetLodSnap);
    NVN_HLE(registry, nvnSamplerBuilderGetDevice);
    NVN_HLE(registry, nvnSamplerBuilderGetMinMagFilter);
    NVN_HLE(registry, nvnSamplerBuilderGetWrapMode);
    NVN_HLE(registry, nvnSamplerBuilderGetLodClamp);
    NVN_HLE(registry, nvnSamplerBuilderGetLodBias);
    NVN_HLE(registry, nvnSamplerBuilderGetCompare);
    NVN_HLE(registry, nvnSamplerBuilderGetBorderColor);
    registry.Add<&nvnSamplerBuilderGetBorderColor>("nvnSamplerBuilderGetBorderColori");
    registry.Add<&nvnSamplerBuilderGetBorderColor>("nvnSamplerBuilderGetBorderColorui");
    NVN_HLE(registry, nvnSamplerBuilderGetMaxAnisotropy);
    NVN_HLE(registry, nvnSamplerBuilderGetReductionFilter);
    NVN_HLE(registry, nvnSamplerBuilderGetLodSnap);
    NVN_HLE(registry, nvnSamplerInitialize);
    NVN_HLE(registry, nvnSamplerPoolRegisterSamplerBuilder);
    NVN_HLE(registry, nvnSamplerFinalize);
    NVN_HLE(registry, nvnSamplerSetDebugLabel);
    NVN_HLE(registry, nvnSamplerGetMinMagFilter);
    NVN_HLE(registry, nvnSamplerGetWrapMode);
    NVN_HLE(registry, nvnSamplerGetLodClamp);
    NVN_HLE(registry, nvnSamplerGetLodBias);
    NVN_HLE(registry, nvnSamplerGetCompare);
    NVN_HLE(registry, nvnSamplerGetBorderColor);
    registry.Add<&nvnSamplerGetBorderColor>("nvnSamplerGetBorderColori");
    registry.Add<&nvnSamplerGetBorderColor>("nvnSamplerGetBorderColorui");
    NVN_HLE(registry, nvnSamplerGetMaxAnisotropy);
    NVN_HLE(registry, nvnSamplerGetReductionFilter);
    NVN_HLE(registry, nvnSamplerCompare);
    NVN_HLE(registry, nvnSamplerGetDebugID);
}

}
