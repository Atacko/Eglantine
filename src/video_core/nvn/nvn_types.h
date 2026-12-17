// SPDX-FileCopyrightText: Copyright (c) 2020 h1k421
// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string_view>

#include "common/common_types.h"


namespace VideoCommon::Nvn {


using NVNboolean = u8;
using NVNtextureHandle = u64;
using NVNimageHandle = u64;
using NVNcommandHandle = u64;
using NVNbufferAddress = u64;
using NVNtextureAddress = u64;
using NVNdebugDomainId = s32;
using NVNstorageClass = s32;

inline constexpr s32 kDeviceInfoLastNvn1 = 0x61;
inline constexpr s32 kDeviceInfoLastNvn2 = 0xA9;


#include "video_core/nvn/nvn_enums.inc"


struct NVNrectangle {
    s32 x;
    s32 y;
    s32 width;
    s32 height;
};

struct NVNbufferRange {
    NVNbufferAddress address;
    u64 size;
};

struct NVNcopyRegion {
    s32 xoffset;
    s32 yoffset;
    s32 zoffset;
    s32 width;
    s32 height;
    s32 depth;
};

struct NVNshaderData {
    NVNbufferAddress data;
    u64 control;
};

struct NVNcounterData {
    u64 counter;
    u64 timestamp;
};

struct NVNseparateTextureHandle {
    u64 value;
};

struct NVNseparateSamplerHandle {
    u64 value;
};

struct NVNdrawTextureRegion {
    float x0;
    float y0;
    float x1;
    float y1;
};

struct NVNtextureSparseTileLayout {
    s32 numTiledLevels;
    s32 tileWidth;
    s32 tileHeight;
    s32 tileDepth;
    std::array<u8, 16> reserved;
};

struct NVNpackagedTextureLayout {
    std::array<u8, 8> layout;
};

struct NVNmappingRequest {
    u64 physicalPool;
    s64 physicalOffset;
    s64 virtualOffset;
    u64 size;
    NVNstorageClass storageClass;
    u32 pad;
};

struct NVNqueueErrorInfo;


enum class LayoutStatus : u32 {
    Verified,
    Nvn1CarryOver,
    ContradictedByNewerSdk,
    Unknown,
};

#define NVN_OPAQUE_OBJECTS(X)                                                                          \
    X(NVNdevice, 0x3000, 0x3000, Nvn1CarryOver, "")                                                    \
    X(NVNdeviceBuilder, 0x40, 0x40, Nvn1CarryOver, "")                                                 \
    X(NVNqueue, 0x2000, 0x2000, Nvn1CarryOver, "")                                                     \
    X(NVNqueueBuilder, 0x40, 0x40, Nvn1CarryOver, "")                                                  \
    X(NVNwindow, 384, 384, Nvn1CarryOver, "")                                                          \
    X(NVNwindowBuilder, 0x40, 0x40, Nvn1CarryOver, "")                                                 \
    X(NVNtexture, 0xC0, 0x80, ContradictedByNewerSdk,                                                  \
      "0x80 on SDK 16 / NVN 55 (SMBW); a 0x88 host record corrupted the heap")                         \
    X(NVNtextureView, 0x28, 0x10, ContradictedByNewerSdk,                                              \
      "16 bytes on SDK 16 / NVN 55: games keep it in a 16-byte stack slot")                            \
    X(NVNtextureBuilder, 0x80, 0x80, Nvn1CarryOver, "")                                                \
    X(NVNprogram, 0xC0, 0x70, ContradictedByNewerSdk,                                                  \
      "smaller on SMBW; nxnative keeps its record at 0x70")                                            \
    X(NVNcommandBuffer, 0xA0, 0xA0, Nvn1CarryOver,                                                     \
      "guest inlined code writes the byte at +0x10 (SDK 16); see NVNcommandBufferGuestFields")         \
    X(NVNbuffer, 0x30, 0x30, Nvn1CarryOver,                                                            \
      "guest code writes offset at +0x18 and size at +0x20 (SDK 12.3.6); see NVNbufferGuestFields")    \
    X(NVNbufferBuilder, 0x40, 0x40, Nvn1CarryOver, "")                                                 \
    X(NVNsync, 0x40, 0x40, Nvn1CarryOver, "")                                                          \
    X(NVNmemoryPool, 0x100, 0x100, Nvn1CarryOver, "")                                                  \
    X(NVNmemoryPoolBuilder, 0x40, 0x40, Nvn1CarryOver, "")                                             \
    X(NVNtexturePool, 0x20, 0x20, Nvn1CarryOver, "")                                                   \
    X(NVNsamplerPool, 0x20, 0x20, Nvn1CarryOver, "")                                                   \
    X(NVNsampler, 0x30, 0x30, Nvn1CarryOver, "")                                                       \
    X(NVNsamplerBuilder, 0x60, 0x60, Nvn1CarryOver, "")                                                \
    X(NVNevent, 0x40, 0x40, Nvn1CarryOver, "")                                                         \
    X(NVNeventBuilder, 0x20, 0x20, Nvn1CarryOver, "")                                                  \
    X(NVNblendState, 0x8, 0x8, Nvn1CarryOver, "")                                                      \
    X(NVNcolorState, 0x4, 0x4, Nvn1CarryOver, "")                                                      \
    X(NVNchannelMaskState, 0x4, 0x4, Nvn1CarryOver, "")                                                \
    X(NVNpolygonState, 0x4, 0x4, Nvn1CarryOver, "")                                                    \
    X(NVNdepthStencilState, 0x8, 0x8, Nvn1CarryOver, "")                                               \
    X(NVNvertexAttribState, 0x4, 0x4, Nvn1CarryOver, "")                                               \
    X(NVNvertexStreamState, 0x8, 0x8, Nvn1CarryOver, "")                                               \
    X(NVNmultisampleState, 0x18, 0x18, Nvn1CarryOver, "")

#define NVN_DECLARE_OPAQUE(type, size, min_size, status, note)                                        \
    struct type {                                                                                      \
        alignas((size) >= 8 ? 8 : (size)) std::array<u8, (size)> reserved;                             \
    };                                                                                                 \
    inline constexpr u32 SizeOf##type = (size);
NVN_OPAQUE_OBJECTS(NVN_DECLARE_OPAQUE)
#undef NVN_DECLARE_OPAQUE

struct NVNbufferGuestFields {
    std::array<u8, 0x18> head;
    u64 offset;
    u64 size;
    std::array<u8, 0x8> tail;
};
inline constexpr u32 kBufferOffsetFieldOffset = 0x18;
inline constexpr u32 kBufferSizeFieldOffset = 0x20;

struct NVNcommandBufferGuestFields {
    std::array<u8, 0x10> head;
    u8 guest_byte;
    std::array<u8, 0xA0 - 0x11> tail;
};
inline constexpr u32 kCommandBufferGuestByteOffset = 0x10;


struct LayoutEntry {
    std::string_view name;
    u32 size;
    u32 min_known_size;
    LayoutStatus status;
    std::string_view note;
};

inline constexpr auto LayoutTable = std::to_array<LayoutEntry>({
#define NVN_LAYOUT_OPAQUE(type, size, min_size, status, note)                                         \
    LayoutEntry{#type, size, min_size, LayoutStatus::status, note},
    NVN_OPAQUE_OBJECTS(NVN_LAYOUT_OPAQUE)
#undef NVN_LAYOUT_OPAQUE
    LayoutEntry{"NVNrectangle", sizeof(NVNrectangle), sizeof(NVNrectangle), LayoutStatus::Verified, ""},
    LayoutEntry{"NVNbufferRange", sizeof(NVNbufferRange), sizeof(NVNbufferRange), LayoutStatus::Verified, ""},
    LayoutEntry{"NVNcopyRegion", sizeof(NVNcopyRegion), sizeof(NVNcopyRegion), LayoutStatus::Verified, ""},
    LayoutEntry{"NVNshaderData", sizeof(NVNshaderData), sizeof(NVNshaderData), LayoutStatus::Verified,
                "control is a guest pointer"},
    LayoutEntry{"NVNcounterData", sizeof(NVNcounterData), sizeof(NVNcounterData), LayoutStatus::Verified, ""},
    LayoutEntry{"NVNseparateTextureHandle", sizeof(NVNseparateTextureHandle), sizeof(NVNseparateTextureHandle),
                LayoutStatus::Verified, ""},
    LayoutEntry{"NVNseparateSamplerHandle", sizeof(NVNseparateSamplerHandle), sizeof(NVNseparateSamplerHandle),
                LayoutStatus::Verified, ""},
    LayoutEntry{"NVNdrawTextureRegion", sizeof(NVNdrawTextureRegion), sizeof(NVNdrawTextureRegion),
                LayoutStatus::Verified, ""},
    LayoutEntry{"NVNtextureSparseTileLayout", sizeof(NVNtextureSparseTileLayout),
                sizeof(NVNtextureSparseTileLayout), LayoutStatus::Verified, ""},
    LayoutEntry{"NVNpackagedTextureLayout", sizeof(NVNpackagedTextureLayout), sizeof(NVNpackagedTextureLayout),
                LayoutStatus::Verified, ""},
    LayoutEntry{"NVNmappingRequest", sizeof(NVNmappingRequest), sizeof(NVNmappingRequest),
                LayoutStatus::Verified, "nvn.h has `char dummy[1]`; real size 0x28 per nxnative"},
    LayoutEntry{"NVNqueueErrorInfo", 0, 0, LayoutStatus::Unknown, "nvn.h has `char dummy[1]`; layout unknown"},
});

[[nodiscard]] constexpr size_t CountLayoutStatus(LayoutStatus status) {
    size_t count = 0;
    for (const LayoutEntry& entry : LayoutTable) {
        count += entry.status == status ? 1 : 0;
    }
    return count;
}

[[nodiscard]] constexpr const LayoutEntry* FindLayout(std::string_view name) {
    for (const LayoutEntry& entry : LayoutTable) {
        if (entry.name == name) {
            return &entry;
        }
    }
    return nullptr;
}


enum class FunctionId : u32 {
#define NVN_FUNCTION(id, name, has_signature) name = id,
#include "video_core/nvn/nvn_functions.inc"
#undef NVN_FUNCTION
};

struct FunctionInfo {
    u32 id;
    std::string_view name;
    bool has_signature;
};

inline constexpr auto FunctionTable = std::to_array<FunctionInfo>({
#define NVN_FUNCTION(id, name, has_signature) FunctionInfo{id, #name, has_signature != 0},
#include "video_core/nvn/nvn_functions.inc"
#undef NVN_FUNCTION
});
inline constexpr size_t NumFunctions = FunctionTable.size();

struct SignatureInfo {
    u32 id;
    std::string_view name;
    std::string_view return_type;
    std::string_view parameters;
};

inline constexpr auto SignatureTable = std::to_array<SignatureInfo>({
#define NVN_SIGNATURE(id, name, ret, params) SignatureInfo{id, #name, ret, params},
#include "video_core/nvn/nvn_signatures.inc"
#undef NVN_SIGNATURE
});

[[nodiscard]] constexpr std::optional<u32> FindFunctionId(std::string_view name) {
    for (const FunctionInfo& info : FunctionTable) {
        if (info.name == name) {
            return info.id;
        }
    }
    return std::nullopt;
}

[[nodiscard]] constexpr std::string_view FunctionName(u32 id) {
    return id < FunctionTable.size() ? FunctionTable[id].name : std::string_view{};
}

[[nodiscard]] constexpr const SignatureInfo* FindSignature(u32 id) {
    size_t lo = 0;
    size_t hi = SignatureTable.size();
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (SignatureTable[mid].id < id) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo < SignatureTable.size() && SignatureTable[lo].id == id ? &SignatureTable[lo] : nullptr;
}


#define NVN_CHECK_OPAQUE(type, size, min_size, status, note)                                          \
    static_assert(sizeof(type) == (size), #type " size differs from nvn.h");                           \
    static_assert(sizeof(type) == SizeOf##type);                                                       \
    static_assert((min_size) <= (size), #type " min_known_size exceeds size");
NVN_OPAQUE_OBJECTS(NVN_CHECK_OPAQUE)
#undef NVN_CHECK_OPAQUE

static_assert(sizeof(NVNrectangle) == 16);
static_assert(sizeof(NVNbufferRange) == 16);
static_assert(sizeof(NVNcopyRegion) == 24);
static_assert(sizeof(NVNshaderData) == 16);
static_assert(sizeof(NVNcounterData) == 16);
static_assert(sizeof(NVNseparateTextureHandle) == 8);
static_assert(sizeof(NVNseparateSamplerHandle) == 8);
static_assert(sizeof(NVNdrawTextureRegion) == 16);
static_assert(sizeof(NVNtextureSparseTileLayout) == 32);
static_assert(sizeof(NVNpackagedTextureLayout) == 8);
static_assert(sizeof(NVNmappingRequest) == 0x28);
static_assert(offsetof(NVNmappingRequest, size) == 0x18);
static_assert(offsetof(NVNmappingRequest, storageClass) == 0x20);

static_assert(sizeof(NVNbufferGuestFields) == SizeOfNVNbuffer);
static_assert(offsetof(NVNbufferGuestFields, offset) == kBufferOffsetFieldOffset);
static_assert(offsetof(NVNbufferGuestFields, size) == kBufferSizeFieldOffset);
static_assert(sizeof(NVNcommandBufferGuestFields) == SizeOfNVNcommandBuffer);
static_assert(offsetof(NVNcommandBufferGuestFields, guest_byte) == kCommandBufferGuestByteOffset);

static_assert(SizeOfNVNtexture >= 16 && SizeOfNVNsync >= 16 && SizeOfNVNsamplerPool >= 16);

static_assert(NumFunctions == 734, "names.txt has 734 names");
static_assert(static_cast<u32>(FunctionId::nvnDeviceBuilderSetDefaults) == 0);

}
