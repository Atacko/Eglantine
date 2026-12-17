// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <span>

#include "common/common_types.h"
#include "video_core/nvn/sink.h"

namespace VideoCommon::Nvn {

inline constexpr u32 RECORD_FORMAT_VERSION = 7;

struct RecordHeader {
    u16 op;
    u16 flags;
    u32 size;
};
static_assert(sizeof(RecordHeader) == 8);

enum class Op : u16 {
    End = 0,
    CallList = 1,
    ClearTexture = 2,
    ClearBuffer = 3,
    CopyBufferToBuffer = 4,
    CopyBufferToTexture = 5,
    CopyTextureToBuffer = 6,
    CopyTextureToTexture = 7,
    FenceSync = 8,
    SignalEvent = 9,
    WaitSync = 10,
    WaitEvent = 11,

    SetRenderTargets = 32,
    ClearColor = 33,
    ClearDepthStencil = 34,
    SetViewports = 35,
    SetScissors = 36,
    SetDepthRanges = 37,
    BindProgram = 38,
    BindState = 39,
    BindVertexAttribs = 40,
    BindVertexStreams = 41,
    BindVertexBuffers = 42,
    BindUniformBuffers = 43,
    BindStorageBuffers = 44,
    BindTextures = 45,
    BindSeparateTextures = 46,
    BindSeparateSamplers = 47,
    BindImages = 48,
    SetStencil = 49,
    SetPolygonOffset = 50,
    Draw = 51,
    DrawIndexed = 52,
    Dispatch = 53,
    Barrier = 54,
    SetTexturePool = 55,
    SetSamplerPool = 56,
    SetBlendColor = 57,
    SetDepthClamp = 58,
    SetAlphaRef = 59,
    PushConstants = 60,
    UpdateUniformBuffer = 61,
    ReportValue = 62,
    ReportCounter = 63,
    ResetCounter = 64,
    SetRenderCondition = 65,
    DrawTexture = 66,
    SetPrimitiveRestart = 67,
    SetViewportSwizzles = 68,
    BindTransformFeedbackBuffer = 69,
    TransformFeedbackState = 70,
    SetRasterizerDiscard = 71,
    SetSampleMask = 72,
    SetPointSize = 73,
    SetLineWidth = 74,
    DrawTransformFeedback = 75,
    EvaluateDlss = 76,
    DrawMeshTasks = 77,
    SetProvokingVertex = 78,
};

struct CopyRegion {
    s32 x, y, z, width, height, depth;
};

struct TextureRef {
    u64 serial;
    u32 level;
    u32 layer;
};

struct ClearTexturePayload {
    TextureRef texture;
    CopyRegion region;
    u32 layer_count;
    u32 is_integer;
    u32 color[4];
};

struct ClearBufferPayload {
    u64 address;
    u64 size;
    u32 value;
    u32 pad;
};

struct CopyBufferToBufferPayload {
    u64 src;
    u64 dst;
    u64 size;
    u32 flags;
    u32 pad;
};

struct CopyBufferTexturePayload {
    u64 buffer;
    TextureRef texture;
    CopyRegion region;
    u32 row_stride;
    u32 image_stride;
    u32 flags;
    u32 pad;
};

struct CopyTextureToTexturePayload {
    TextureRef src;
    CopyRegion src_region;
    TextureRef dst;
    CopyRegion dst_region;
    u32 flags;
    u32 pad;
};

struct FenceSyncPayload {
    u64 sync_serial;
    u32 condition;
    u32 flags;
};

struct SignalEventPayload {
    u64 event_serial;
    u64 event_address;
    u32 mode;
    u32 value;
};

struct WaitEventPayload {
    u64 event_address;
    u32 mode;
    u32 value;
};

struct WaitSyncPayload {
    u64 sync_serial;
};

struct CallListPayload {
    u64 handle;
};

static_assert(sizeof(CopyRegion) == 24);
static_assert(sizeof(TextureRef) == 16);
static_assert(sizeof(ClearTexturePayload) == 64);
static_assert(sizeof(ClearBufferPayload) == 24);
static_assert(sizeof(CopyBufferToBufferPayload) == 32);
static_assert(sizeof(CopyBufferTexturePayload) == 64);
static_assert(sizeof(CopyTextureToTexturePayload) == 88);
static_assert(sizeof(FenceSyncPayload) == 16);
static_assert(sizeof(SignalEventPayload) == 24);
static_assert(sizeof(WaitEventPayload) == 16);
static_assert(sizeof(WaitSyncPayload) == 8);
static_assert(sizeof(CallListPayload) == 8);


inline constexpr u16 RECORD_FLAG_DEFERRED = 1;

enum class StateKind : u32 { Blend = 0, Color = 1, ChannelMask = 2, Multisample = 3, Polygon = 4, DepthStencil = 5 };
inline constexpr u32 STATE_OBJECT_SIZES[6] = {8, 4, 4, 10, 4, 8};

struct BufferRange {
    u64 address;
    u64 size;
};
struct ViewportRect {
    f32 x, y, width, height;
};
struct ScissorRect {
    s32 x, y, width, height;
};
struct DepthRange {
    f32 near_plane, far_plane;
};
struct VertexStreamState {
    u32 stride;
    u32 divisor;
};

struct RenderTargetRef {
    TextureRef texture;
    TextureViewDesc view;
};
struct SetRenderTargetsPayload {
    u32 color_count;
    u32 has_depth;
};
struct ClearColorPayload {
    s32 index;
    u32 mask;
    u32 is_integer;
    u32 pad;
    u32 color[4];
};
struct ClearDepthStencilPayload {
    f32 depth;
    u32 depth_mask;
    s32 stencil;
    u32 stencil_mask;
};
struct SetViewportsPayload {
    u32 first;
    u32 count;
};
struct SetScissorsPayload {
    u32 first;
    u32 count;
};
struct SetDepthRangesPayload {
    u32 first;
    u32 count;
};
struct BindProgramPayload {
    u64 program_serial;
    u32 stages;
    u32 pad;
};
struct BindStatePayload {
    u32 kind;
    u32 size;
};
struct BindVertexAttribsPayload {
    u32 first;
    u32 count;
};
struct BindVertexStreamsPayload {
    u32 first;
    u32 count;
};
struct BindVertexBuffersPayload {
    u32 first;
    u32 count;
};
struct BindBuffersPayload {
    u32 stage;
    u32 first;
    u32 count;
    u32 pad;
    u64 src;
};
struct BindHandlesPayload {
    u32 stage;
    u32 first;
    u32 count;
    u32 pad;
    u64 src;
    u32 tex_base;
    u32 samp_base;
};
struct SetStencilPayload {
    s32 face;
    u32 which;
    s32 value;
    u32 pad;
};
struct SetPolygonOffsetPayload {
    f32 factor, units, clamp;
    u32 pad;
};
struct DrawPayload {
    u32 mode;
    s32 first;
    u32 count;
    u32 instance_count;
    u32 base_instance;
    u32 max_draws;
    u64 indirect;
    u64 count_address;
    u32 stride;
    u32 pad;
};
struct DrawIndexedPayload {
    u32 mode;
    u32 index_type;
    u32 count;
    s32 base_vertex;
    u32 base_instance;
    u32 instance_count;
    u64 index_address;
    u64 indirect;
    u64 count_address;
    u32 max_draws;
    u32 stride;
};
struct DispatchPayload {
    u32 x, y, z;
    u32 pad;
    u64 indirect; // != 0: group counts read by the GPU at this address
    u64 caller;
};
struct BarrierPayload {
    u32 bits;
    u32 pad;
};
struct SetPoolPayload {
    u64 pool_serial;
    u32 base;
    u32 pad;
};
struct SetBlendColorPayload {
    f32 color[4];
};
struct EnablePayload {
    u32 enable;
    u32 pad;
};
struct SetAlphaRefPayload {
    f32 reference;
    u32 pad;
};
struct PushConstantsPayload {
    u32 compute;
    u32 offset;
    u32 size;
    u32 pad;
    u64 word;
};
struct UpdateUniformBufferPayload {
    u64 address;
    u64 size;
};
struct ReportValuePayload {
    u64 address;
    u32 value;
    u32 pad;
};
struct ReportCounterPayload {
    u64 address;
    u32 counter_type;
    u32 pad;
};
struct ResetCounterPayload {
    u32 counter_type;
    u32 pad;
};
struct SetRenderConditionPayload {
    u32 kind;
    u32 mode;
    u64 address;
};
struct DrawTexturePayload {
    u64 handle;
    f32 dst[4];
    f32 src[4];
};
struct SetPrimitiveRestartPayload {
    u32 enable;
    u32 index;
};
struct SetViewportSwizzlesPayload {
    u32 first;
    u32 count;
};
struct BindTransformFeedbackBufferPayload {
    u32 index;
    u32 pad;
    u64 address;
    u64 size;
};
struct TransformFeedbackStatePayload {
    u32 what;
    u32 pad;
    u64 address;
};
struct DrawTransformFeedbackPayload {
    u32 mode;
    u32 pad;
    u64 address;
};
struct DrawMeshTasksPayload {
    u32 dims;
    u32 first;
    u32 x, y, z;
    u32 max_draws;
    u64 indirect;      // != 0: GPU address of the arguments
    u64 count_address; // != 0: *IndirectCount entries' u32 draw count
    u32 stride;
    u32 pad;
};
struct U32Payload {
    u32 value;
    u32 pad;
};
struct F32Payload {
    f32 value;
    u32 pad;
};

struct DlssRect {
    s32 x, y;
};

inline constexpr u32 DLSS_FLAG_LDR = 0x1;
inline constexpr u32 DLSS_FLAG_MV_LOW_RES = 0x2;
inline constexpr u32 DLSS_FLAG_MV_JITTERED = 0x4;
inline constexpr u32 DLSS_FLAG_DEPTH_INVERTED = 0x8;
inline constexpr u32 DLSS_FLAG_AUTO_EXPOSURE = 0x40;
inline constexpr u32 DLSS_FLAG_OUTPUT_SUBRECTS = 1u << 28;
inline constexpr u32 DLSS_FLAG_EXTRA_STORAGE = 1u << 29;
inline constexpr u32 DLSS_FLAGS_TO_NGX = 0x4e;

struct EvaluateDlssPayload {
    RenderTargetRef input;
    RenderTargetRef output;
    RenderTargetRef motion_vectors;
    RenderTargetRef depth;
    RenderTargetRef bias;
    RenderTargetRef exposure;
    DlssRect input_base;
    DlssRect depth_base;
    DlssRect motion_vector_base;
    DlssRect bias_base;
    DlssRect output_base;
    s32 input_width;
    s32 input_height;
    s32 output_width;
    s32 output_height;
    f32 motion_scale[2];
    f32 jitter[2];
    f32 pre_exposure;
    u32 history_reset;
    u32 flags;
    u32 method;
    u32 preset;
    u32 network;
};

static_assert(sizeof(RenderTargetRef) == 40);
static_assert(sizeof(ClearColorPayload) == 32);
static_assert(sizeof(BindBuffersPayload) == 24);
static_assert(sizeof(BindHandlesPayload) == 32);
static_assert(sizeof(DrawPayload) == 48);
static_assert(sizeof(DrawIndexedPayload) == 56);
static_assert(sizeof(DispatchPayload) == 32);
static_assert(sizeof(PushConstantsPayload) == 24);
static_assert(sizeof(DrawTexturePayload) == 40);
static_assert(sizeof(EvaluateDlssPayload) == 336);
static_assert(sizeof(DrawMeshTasksPayload) == 48);

template <typename T>
[[nodiscard]] inline const T* RecordPayload(const RecordHeader* header) {
    return reinterpret_cast<const T*>(header + 1);
}

template <typename Element, typename Prefix>
[[nodiscard]] inline const Element* TrailingArray(const Prefix* prefix) {
    return reinterpret_cast<const Element*>(prefix + 1);
}

class RecordReader {
public:
    explicit RecordReader(const u64* words, size_t count) : cursor{words}, end{words + count} {}

    [[nodiscard]] const RecordHeader* Next() {
        if (cursor >= end) {
            return nullptr;
        }
        const auto* header = reinterpret_cast<const RecordHeader*>(cursor);
        if (header->op == static_cast<u16>(Op::End) || header->size < sizeof(RecordHeader) ||
            (header->size & 7) != 0 || cursor + header->size / 8 > end) {
            return nullptr;
        }
        cursor += header->size / 8;
        return header;
    }

    [[nodiscard]] const u64* Cursor() const {
        return cursor;
    }

private:
    const u64* cursor;
    const u64* end;
};

[[nodiscard]] inline Op RecordOp(const RecordHeader* header) {
    return static_cast<Op>(header->op);
}

[[nodiscard]] inline bool IsEndOnlyList(std::span<const u64> words) {
    if (words.size() != 1) {
        return false;
    }
    const auto* header = reinterpret_cast<const RecordHeader*>(words.data());
    return RecordOp(header) == Op::End && header->flags == 0 &&
           header->size == sizeof(RecordHeader);
}

[[nodiscard]] inline bool IsDeferrableOp(Op op) {
    return op >= Op::BindUniformBuffers && op <= Op::BindImages;
}

[[nodiscard]] inline u32 RecordPayloadSize(const RecordHeader* header) {
    return header->size - static_cast<u32>(sizeof(RecordHeader));
}

}
