// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <array>
#include <tuple>
#include <stdint.h>

#if defined(ARCHITECTURE_x86_64)
#include <immintrin.h>
#endif

extern "C" {
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wconversion"
#endif
#include <libswscale/swscale.h>
#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
}

#include "common/alignment.h"
#include "common/assert.h"
#include "common/bit_field.h"
#include "common/logging.h"
#include "common/polyfill_thread.h"
#include "common/settings.h"

#include "video_core/engines/maxwell_3d.h"
#include "video_core/guest_memory.h"
#include "video_core/host1x/host1x.h"
#include "video_core/host1x/nvdec.h"
#include "video_core/host1x/vic.h"
#include "video_core/memory_manager.h"
#include "video_core/textures/decoders.h"

#if defined(ARCHITECTURE_x86_64)
#include "common/cpu_features.h"
#endif

#if defined(ARCHITECTURE_x86_64) \
    && (defined(_MSC_VER) \
    || (defined(__GNUC__) && defined(__SSE4_1__)) \
    || (defined(__clang__) && defined(__SSE4_1__)))
#define COMPILED_HAS_SSE41 1
#else
#define COMPILED_HAS_SSE41 0
#endif

namespace Tegra::Host1x {
namespace {

static bool HasSSE41() {
#ifdef ARCHITECTURE_x86_64
    return Common::g_cpu_caps.sse4_1;
#else
    return false;
#endif
}

void SwizzleSurface(std::span<u8> output, u32 out_stride, std::span<const u8> input, u32 in_stride, u32 height) noexcept {
    u32 const x_mask = 0xFFFFFFD2u, y_mask = 0x2Cu;
    u32 offs_x = 0, offs_y = 0;
    for (size_t y = 0; y < height; y += 2) {
        auto dst_line = output.data() + offs_y * 16;
        auto const src_line = input.data() + u32(y) * (in_stride / 16) * 16;

        auto offs_line = offs_x;
        for (u32 x = 0; x < in_stride; x += 16) {
            std::memcpy(&dst_line[offs_line * 16], &src_line[x], 16);
            std::memcpy(&dst_line[offs_line * 16 + 16], &src_line[x + in_stride], 16);
            offs_line = (offs_line - x_mask) & x_mask;
        }
        offs_y = (offs_y - y_mask) & y_mask;
        offs_x += offs_y ? 0 : out_stride;
    }
}

}

Vic::Vic(Host1x& host1x_, s32 id_, u32 syncpt) noexcept
    : CDmaPusher{host1x_, id_}
    , id{id_}
    , syncpoint{syncpt}
{
    LOG_INFO(HW_GPU, "Created vic {}", id);
}

Vic::~Vic() noexcept {
    LOG_INFO(HW_GPU, "Destroying vic {}", id);
    host1x.frame_queue.Close(id);
}

void Vic::ProcessMethod(u32 method, u32 arg) noexcept {
    LOG_TRACE(HW_GPU, "Vic {} method {:#x}", id, u32(method));
    regs.reg_array[method] = arg;
    switch (Method(method * sizeof(u32))) {
    case Method::Execute:
        Execute();
        break;
    default:
        break;
    }
}

void Vic::Execute() noexcept {
    ConfigStruct config{};
    host1x.gmmu_manager.ReadBlock(regs.config_struct_offset.Address(), &config, sizeof(ConfigStruct));

    auto output_width = config.output_surface_config.out_surface_width + 1;
    auto output_height = config.output_surface_config.out_surface_height + 1;
    output_surface.resize(output_width * output_height);

    if (Settings::values.nvdec_emulation.GetValue() != Settings::NvdecEmulation::Off) {
        bool decoded_frame = false;
        for (size_t i = 0; i < config.slot_structs.size(); i++) {
            if (auto& slot_config = config.slot_structs[i]; slot_config.config.slot_enable) {
                auto const luma_offset = regs.surfaces[i][SurfaceIndex::Current].luma.Address();
                if (nvdec_id == -1)
                    nvdec_id = host1x.frame_queue.VicFindNvdecFdFromOffset(luma_offset);
                if (auto frame = host1x.frame_queue.GetFrame(nvdec_id, luma_offset); frame.get()) {
                    switch (frame->GetPixelFormat()) {
                    case AV_PIX_FMT_YUV420P:
                        ReadY8__V8U8_N420(slot_config, regs.surfaces[i], std::move(frame), true);
                        break;
                    case AV_PIX_FMT_NV12:
                        ReadY8__V8U8_N420(slot_config, regs.surfaces[i], std::move(frame), false);
                        break;
                    default:
                        UNIMPLEMENTED_MSG("Unimplemented slot pixel format {}", u32(slot_config.surface_config.slot_pixel_format.Value()));
                        break;
                    }
                    Blend(config, slot_config, config.output_surface_config.out_pixel_format);
                    decoded_frame = true;
                } else {
                    LOG_TRACE(HW_GPU, "Vic {} failed to get frame with offset {:#X}", id, luma_offset);
                }
            }
        }
        if (decoded_frame) {
            has_decoded_frame = true;
        } else if (!has_decoded_frame) {
            return;
        }
    } else {
        std::fill(output_surface.begin(), output_surface.end(), Pixel{});
    }

    auto const format = config.output_surface_config.out_pixel_format;
    switch (format) {
    case VideoPixelFormat::A8B8G8R8:
    case VideoPixelFormat::X8B8G8R8:
    case VideoPixelFormat::A8R8G8B8:
        WriteABGR(config.output_surface_config, format);
        break;
    case VideoPixelFormat::Y8__V8U8_N420:
        WriteY8__V8U8_N420(config.output_surface_config);
        break;
    default:
        UNIMPLEMENTED_MSG("Unknown video pixel format {}", format.Value());
        break;
    }
}

void Vic::ReadProgressiveY8__V8U8_N420(const SlotStruct& slot, std::span<const PlaneOffsets> offsets, std::shared_ptr<const FFmpeg::Frame> frame, bool planar, bool interlaced) noexcept {
    auto const out_luma_width = slot.surface_config.slot_surface_width + 1;
    auto const out_luma_height = (slot.surface_config.slot_surface_height + 1) * (interlaced ? 2 : 1);
    auto const out_luma_stride = out_luma_width;

    auto const in_luma_width = (std::min)(frame->GetWidth(), s32(out_luma_width));
    auto const in_luma_height = (std::min)(frame->GetHeight(), s32(out_luma_height));
    auto const in_luma_stride = frame->GetStride(0);

    auto const in_chroma_stride{frame->GetStride(1)};

    auto const* luma_buffer{frame->GetPlane(0)};
    auto const* chroma_u_buffer{frame->GetPlane(1)};
    auto const* chroma_v_buffer{frame->GetPlane(2)};

    LOG_TRACE(HW_GPU,
        "Reading frame"
        "\ninput luma {}x{} stride {} chroma {}x{} stride {}\n"
        "output luma {}x{} stride {} chroma {}x{} stride {}",
        in_luma_width, in_luma_height, in_luma_stride, in_luma_width / 2, in_luma_height / 2,
        in_chroma_stride, out_luma_width, out_luma_height, out_luma_stride, out_luma_width,
        out_luma_height, out_luma_stride);

    slot_surface.resize_destructive(out_luma_width * out_luma_height);
    if (COMPILED_HAS_SSE41 && HasSSE41() && in_luma_width % 16 == 0) {
#if COMPILED_HAS_SSE41
        auto const alpha_linear = u16(slot.config.planar_alpha.Value());
        auto const alpha = _mm_slli_epi64(_mm_set1_epi64x(s64(slot.config.planar_alpha.Value())), 48);

        auto const shuffle_mask = _mm_set_epi8(13, 15, 14, 12, 9, 11, 10, 8, 5, 7, 6, 4, 1, 3, 2, 0);
        auto const sse_aligned_width = Common::AlignDown(in_luma_width, 16);

        for (s32 y = 0; y < in_luma_height; y++) {
            auto const src_luma{y * in_luma_stride};
            auto const src_chroma{(y / 2) * in_chroma_stride};
            auto const dst{y * out_luma_stride};
            s32 x = 0;
            for (; x < sse_aligned_width; x += 16) {
                // clang-format off
                _mm_prefetch((const char*)&luma_buffer[src_luma + x + 16], _MM_HINT_T0);

                auto luma0 = _mm_loadl_epi64((__m128i*)&luma_buffer[src_luma + x + 0]);
                auto luma1 = _mm_loadl_epi64((__m128i*)&luma_buffer[src_luma + x + 8]);

                __m128i chroma;

                if (planar) {
                    _mm_prefetch((const char*)&chroma_u_buffer[src_chroma + x / 2 + 8], _MM_HINT_T0);
                    _mm_prefetch((const char*)&chroma_v_buffer[src_chroma + x / 2 + 8], _MM_HINT_T0);

                    auto chroma_u0 = _mm_loadl_epi64((__m128i*)&chroma_u_buffer[src_chroma + x / 2]);
                    auto chroma_v0 = _mm_loadl_epi64((__m128i*)&chroma_v_buffer[src_chroma + x / 2]);

                    chroma = _mm_unpacklo_epi8(chroma_u0, chroma_v0);
                } else {
                    _mm_prefetch((const char*)&chroma_u_buffer[src_chroma + x / 2 + 8], _MM_HINT_T0);

                    chroma = _mm_load_si128((__m128i*)&chroma_u_buffer[src_chroma + x]);
                }

                luma0 = _mm_cvtepu8_epi16(luma0);
                luma1 = _mm_cvtepu8_epi16(luma1);

                auto chroma00 = _mm_unpacklo_epi16(chroma, chroma);
                auto chroma01 = _mm_unpackhi_epi16(chroma, chroma);

                auto yuv0 = _mm_unpacklo_epi16(luma0, chroma00);
                auto yuv1 = _mm_unpackhi_epi16(luma0, chroma00);
                auto yuv2 = _mm_unpacklo_epi16(luma1, chroma01);
                auto yuv3 = _mm_unpackhi_epi16(luma1, chroma01);

                yuv0 = _mm_shuffle_epi8(yuv0, shuffle_mask);
                yuv1 = _mm_shuffle_epi8(yuv1, shuffle_mask);
                yuv2 = _mm_shuffle_epi8(yuv2, shuffle_mask);
                yuv3 = _mm_shuffle_epi8(yuv3, shuffle_mask);

                auto yuv01 = _mm_cvtepu8_epi16(yuv0);
                auto yuv23 = _mm_cvtepu8_epi16(_mm_srli_si128(yuv0, 8));
                auto yuv45 = _mm_cvtepu8_epi16(yuv1);
                auto yuv67 = _mm_cvtepu8_epi16(_mm_srli_si128(yuv1, 8));
                auto yuv89 = _mm_cvtepu8_epi16(yuv2);
                auto yuv1011 = _mm_cvtepu8_epi16(_mm_srli_si128(yuv2, 8));
                auto yuv1213 = _mm_cvtepu8_epi16(yuv3);
                auto yuv1415 = _mm_cvtepu8_epi16(_mm_srli_si128(yuv3, 8));

                yuv01 = _mm_slli_epi16(yuv01, 2);
                yuv23 = _mm_slli_epi16(yuv23, 2);
                yuv45 = _mm_slli_epi16(yuv45, 2);
                yuv67 = _mm_slli_epi16(yuv67, 2);
                yuv89 = _mm_slli_epi16(yuv89, 2);
                yuv1011 = _mm_slli_epi16(yuv1011, 2);
                yuv1213 = _mm_slli_epi16(yuv1213, 2);
                yuv1415 = _mm_slli_epi16(yuv1415, 2);

                yuv01 = _mm_or_si128(yuv01, alpha);
                yuv23 = _mm_or_si128(yuv23, alpha);
                yuv45 = _mm_or_si128(yuv45, alpha);
                yuv67 = _mm_or_si128(yuv67, alpha);
                yuv89 = _mm_or_si128(yuv89, alpha);
                yuv1011 = _mm_or_si128(yuv1011, alpha);
                yuv1213 = _mm_or_si128(yuv1213, alpha);
                yuv1415 = _mm_or_si128(yuv1415, alpha);

                _mm_store_si128((__m128i*)&slot_surface[dst + x + 0], yuv01);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 2], yuv23);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 4], yuv45);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 6], yuv67);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 8], yuv89);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 10], yuv1011);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 12], yuv1213);
                _mm_store_si128((__m128i*)&slot_surface[dst + x + 14], yuv1415);
            }
            for (; x < in_luma_width; x++) {
                slot_surface[dst + x].r = u16(luma_buffer[src_luma + x] << 2);
                if (planar) {
                    slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + x / 2] << 2);
                    slot_surface[dst + x].b = u16(chroma_v_buffer[src_chroma + x / 2] << 2);
                } else {
                    slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + (x & ~1) + 0] << 2);
                    slot_surface[dst + x].b = u16(chroma_u_buffer[src_chroma + (x & ~1) + 1] << 2);
                }
                slot_surface[dst + x].a = alpha_linear;
            }
        }
#endif
    } else {
        auto const alpha = u16(slot.config.planar_alpha.Value());
        for (size_t y = 0; y < size_t(in_luma_height); y++) {
            auto const src_luma = y * in_luma_stride;
            auto const src_chroma = (y / 2) * in_chroma_stride;
            auto const dst = y * out_luma_stride;
            for (size_t x = 0; x < size_t(in_luma_width); x++) {
                slot_surface[dst + x].r = u16(luma_buffer[src_luma + x] << 2);
                if (planar) {
                    slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + x / 2] << 2);
                    slot_surface[dst + x].b = u16(chroma_v_buffer[src_chroma + x / 2] << 2);
                } else {
                    slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + (x & ~1) + 0] << 2);
                    slot_surface[dst + x].b = u16(chroma_u_buffer[src_chroma + (x & ~1) + 1] << 2);
                }
                slot_surface[dst + x].a = alpha;
            }
        }
    }
}

void Vic::ReadInterlacedY8__V8U8_N420(const SlotStruct& slot, std::span<const PlaneOffsets> offsets, std::shared_ptr<const FFmpeg::Frame> frame, bool planar, bool top_field) noexcept {
    if(planar) {
        auto const out_luma_width{slot.surface_config.slot_surface_width + 1};
        auto const out_luma_height{(slot.surface_config.slot_surface_height + 1) * 2};
        auto const out_luma_stride{out_luma_width};

        slot_surface.resize(out_luma_width * out_luma_height);

        auto const in_luma_width = (std::min)(frame->GetWidth(), s32(out_luma_width));
        [[maybe_unused]] auto const in_luma_height = (std::min)(frame->GetHeight(), s32(out_luma_height));
        auto const in_luma_stride{frame->GetStride(0)};

        [[maybe_unused]] auto const in_chroma_width = (frame->GetWidth() + 1) / 2;
        auto const in_chroma_height = (frame->GetHeight() + 1) / 2;
        auto const in_chroma_stride{frame->GetStride(1)};

        auto const* luma_buffer{frame->GetPlane(0)};
        auto const* chroma_u_buffer{frame->GetPlane(1)};
        auto const* chroma_v_buffer{frame->GetPlane(2)};

        LOG_TRACE(HW_GPU, "Reading frame"
            "\ninput luma {}x{} stride {} chroma {}x{} stride {}\n"
            "output luma {}x{} stride {} chroma {}x{} stride {}",
            in_luma_width, in_luma_height, in_luma_stride, in_chroma_width, in_chroma_height,
            in_chroma_stride, out_luma_width, out_luma_height, out_luma_stride,
            out_luma_width / 2, out_luma_height / 2, out_luma_stride);

        auto DecodeBobField = [&]() {
            auto const alpha = u16(slot.config.planar_alpha.Value());
            for (s32 y = s32(top_field == false); y < in_chroma_height * 2; y += 2) {
                auto const src_luma{y * in_luma_stride};
                auto const src_chroma{(y / 2) * in_chroma_stride};
                auto const dst{y * out_luma_stride};
                for (s32 x = 0; x < in_luma_width; x++) {
                    slot_surface[dst + x].r = u16(luma_buffer[src_luma + x] << 2);
                    if(planar) {
                        slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + x / 2] << 2);
                        slot_surface[dst + x].b = u16(chroma_v_buffer[src_chroma + x / 2] << 2);
                    } else {
                        slot_surface[dst + x].g = u16(chroma_u_buffer[src_chroma + (x & ~1) + 0] << 2);
                        slot_surface[dst + x].b = u16(chroma_u_buffer[src_chroma + (x & ~1) + 1] << 2);
                    }
                    slot_surface[dst + x].a = alpha;
                }
                s32 other_line = (top_field ? y + 1 : y - 1) * out_luma_stride;
                std::memcpy(&slot_surface[other_line], &slot_surface[dst], out_luma_width * sizeof(Pixel));
            }
        };

        switch (slot.config.deinterlace_mode) {
        case DxvhadDeinterlaceModePrivate::Weave:
            DecodeBobField();
            break;
        case DxvhadDeinterlaceModePrivate::BobField:
            DecodeBobField();
            break;
        case DxvhadDeinterlaceModePrivate::Disi1:
            DecodeBobField();
            break;
        default:
            LOG_ERROR(HW_GPU, "Deinterlace mode {} not implemented!", s32(slot.config.deinterlace_mode.Value()));
            break;
        }
    } else {
        ReadProgressiveY8__V8U8_N420(slot, offsets, std::move(frame), planar, true);
    }
}

void Vic::ReadY8__V8U8_N420(const SlotStruct& slot, std::span<const PlaneOffsets> offsets, std::shared_ptr<const FFmpeg::Frame> frame, bool planar) noexcept {
    switch (slot.config.frame_format) {
    case DxvhadFrameFormat::Progressive:
        ReadProgressiveY8__V8U8_N420(slot, offsets, std::move(frame), planar, false);
        break;
    case DxvhadFrameFormat::TopField:
        ReadInterlacedY8__V8U8_N420(slot, offsets, std::move(frame), planar, true);
        break;
    case DxvhadFrameFormat::BottomField:
        ReadInterlacedY8__V8U8_N420(slot, offsets, std::move(frame), planar, false);
        break;
    default:
        LOG_ERROR(HW_GPU, "Unknown deinterlace format {}", s32(slot.config.frame_format.Value()));
        break;
    }
}

void Vic::Blend(const ConfigStruct& config, const SlotStruct& slot, VideoPixelFormat format) noexcept {
    auto const add_one = [](u32 const v) -> u32 {
        return v + u32(v > 0);
    };

    auto source_left = add_one(u32(slot.config.source_rect_left.Value()));
    auto source_right = add_one(u32(slot.config.source_rect_right.Value()));
    auto source_top = add_one(u32(slot.config.source_rect_top.Value()));
    auto source_bottom = add_one(u32(slot.config.source_rect_bottom.Value()));

    auto const dest_left = add_one(u32(slot.config.dest_rect_left.Value()));
    auto const dest_right = add_one(u32(slot.config.dest_rect_right.Value()));
    auto const dest_top = add_one(u32(slot.config.dest_rect_top.Value()));
    auto const dest_bottom = add_one(u32(slot.config.dest_rect_bottom.Value()));

    auto rect_left = add_one(u32(config.output_config.target_rect_left.Value()));
    auto rect_right = add_one(u32(config.output_config.target_rect_right.Value()));
    auto rect_top = add_one(u32(config.output_config.target_rect_top.Value()));
    auto rect_bottom = add_one(u32(config.output_config.target_rect_bottom.Value()));

    rect_left = (std::max)(rect_left, dest_left);
    rect_right = (std::min)(rect_right, dest_right);
    rect_top = (std::max)(rect_top, dest_top);
    rect_bottom = (std::min)(rect_bottom, dest_bottom);

    source_left = (std::max)(source_left, rect_left);
    source_right = (std::min)(source_right, rect_right);
    source_top = (std::max)(source_top, rect_top);
    source_bottom = (std::min)(source_bottom, rect_bottom);

    auto const out_surface_width = config.output_surface_config.out_surface_width + 1;
    auto const out_surface_height = config.output_surface_config.out_surface_height + 1;
    auto const in_surface_width = slot.surface_config.slot_surface_width + 1;

    source_bottom = (std::min)(source_bottom, out_surface_height);
    source_right = (std::min)(source_right, out_surface_width);

    [[maybe_unused]] auto const work_width = u32((std::max)(0, s32(source_right) - s32(source_left)));
    [[maybe_unused]] auto const work_height = u32((std::max)(0, s32(source_bottom) - s32(source_top)));

    if (slot.color_matrix.matrix_enable) {
        if (COMPILED_HAS_SSE41 && HasSSE41() && source_left % 8 == 0 && source_right % 8 == 0) {
#if COMPILED_HAS_SSE41
            auto const c0 = _mm_set_epi32(0, s32(slot.color_matrix.matrix_coeff20.Value()), s32(slot.color_matrix.matrix_coeff10.Value()), s32(slot.color_matrix.matrix_coeff00.Value()));
            auto const c1 = _mm_set_epi32(0, s32(slot.color_matrix.matrix_coeff21.Value()), s32(slot.color_matrix.matrix_coeff11.Value()), s32(slot.color_matrix.matrix_coeff01.Value()));
            auto const c2 = _mm_set_epi32(0, s32(slot.color_matrix.matrix_coeff22.Value()), s32(slot.color_matrix.matrix_coeff12.Value()), s32(slot.color_matrix.matrix_coeff02.Value()));
            auto const c3 = _mm_set_epi32(0, s32(slot.color_matrix.matrix_coeff23.Value()), s32(slot.color_matrix.matrix_coeff13.Value()), s32(slot.color_matrix.matrix_coeff03.Value()));

            auto const shift = _mm_set_epi32(0, 0, 0, s32(slot.color_matrix.matrix_r_shift.Value()));

            auto const clamp_min = _mm_set1_epi16(u16(slot.config.soft_clamp_low.Value()));
            auto const clamp_max = _mm_set1_epi16(u16(slot.config.soft_clamp_high.Value()));

            // clang-format off

            auto MatMul = [](__m128i& p, const __m128i& col0, const __m128i& col1, const __m128i& col2, const __m128i& col3, const __m128i& trm_shift) -> __m128i {
                auto r = _mm_shuffle_epi32(p, 0x0);
                auto g = _mm_shuffle_epi32(p, 0x55);
                auto b = _mm_shuffle_epi32(p, 0xAA);

                r = _mm_mullo_epi32(r, col0);
                g = _mm_mullo_epi32(g, col1);
                b = _mm_mullo_epi32(b, col2);

                auto out = _mm_add_epi32(_mm_add_epi32(r, g), b);

                out = _mm_sra_epi32(out, trm_shift);

                out = _mm_add_epi32(out, col3);

                return _mm_srai_epi32(out, 8);
            };

            for (u32 y = source_top; y < source_bottom; y++) {
                auto const src{y * in_surface_width + source_left};
                auto const dst{y * out_surface_width + rect_left};
                for (u32 x = source_left; x < source_right; x += 8) {
                    // clang-format off
                    _mm_prefetch((const char*)&slot_surface[src + x + 8], _MM_HINT_T0);

                    auto p01 = _mm_load_si128((__m128i*)&slot_surface[src + x + 0]);
                    auto p23 = _mm_load_si128((__m128i*)&slot_surface[src + x + 2]);
                    auto p45 = _mm_load_si128((__m128i*)&slot_surface[src + x + 4]);
                    auto p67 = _mm_load_si128((__m128i*)&slot_surface[src + x + 6]);

                    auto p01_lo = _mm_cvtepu16_epi32(p01);
                    auto p01_hi = _mm_cvtepu16_epi32(_mm_srli_si128(p01, 8));
                    auto p23_lo = _mm_cvtepu16_epi32(p23);
                    auto p23_hi = _mm_cvtepu16_epi32(_mm_srli_si128(p23, 8));
                    auto p45_lo = _mm_cvtepu16_epi32(p45);
                    auto p45_hi = _mm_cvtepu16_epi32(_mm_srli_si128(p45, 8));
                    auto p67_lo = _mm_cvtepu16_epi32(p67);
                    auto p67_hi = _mm_cvtepu16_epi32(_mm_srli_si128(p67, 8));

                    auto out0 = MatMul(p01_lo, c0, c1, c2, c3, shift);
                    auto out1 = MatMul(p01_hi, c0, c1, c2, c3, shift);
                    auto out2 = MatMul(p23_lo, c0, c1, c2, c3, shift);
                    auto out3 = MatMul(p23_hi, c0, c1, c2, c3, shift);
                    auto out4 = MatMul(p45_lo, c0, c1, c2, c3, shift);
                    auto out5 = MatMul(p45_hi, c0, c1, c2, c3, shift);
                    auto out6 = MatMul(p67_lo, c0, c1, c2, c3, shift);
                    auto out7 = MatMul(p67_hi, c0, c1, c2, c3, shift);

                    auto done0 = _mm_packus_epi32(out0, out1);
                    auto done1 = _mm_packus_epi32(out2, out3);
                    auto done2 = _mm_packus_epi32(out4, out5);
                    auto done3 = _mm_packus_epi32(out6, out7);

                    done0 = _mm_blend_epi16(done0, p01, 0x88);
                    done1 = _mm_blend_epi16(done1, p23, 0x88);
                    done2 = _mm_blend_epi16(done2, p45, 0x88);
                    done3 = _mm_blend_epi16(done3, p67, 0x88);

                    done0 = _mm_max_epu16(done0, clamp_min);
                    done1 = _mm_max_epu16(done1, clamp_min);
                    done2 = _mm_max_epu16(done2, clamp_min);
                    done3 = _mm_max_epu16(done3, clamp_min);

                    done0 = _mm_min_epu16(done0, clamp_max);
                    done1 = _mm_min_epu16(done1, clamp_max);
                    done2 = _mm_min_epu16(done2, clamp_max);
                    done3 = _mm_min_epu16(done3, clamp_max);

                    _mm_store_si128((__m128i*)&output_surface[dst + x + 0], done0);
                    _mm_store_si128((__m128i*)&output_surface[dst + x + 2], done1);
                    _mm_store_si128((__m128i*)&output_surface[dst + x + 4], done2);
                    _mm_store_si128((__m128i*)&output_surface[dst + x + 6], done3);

                }
            }
#endif
        } else {
            const auto r0c0 = s32(slot.color_matrix.matrix_coeff00.Value());
            const auto r0c1 = s32(slot.color_matrix.matrix_coeff01.Value());
            const auto r0c2 = s32(slot.color_matrix.matrix_coeff02.Value());
            const auto r0c3 = s32(slot.color_matrix.matrix_coeff03.Value());
            const auto r1c0 = s32(slot.color_matrix.matrix_coeff10.Value());
            const auto r1c1 = s32(slot.color_matrix.matrix_coeff11.Value());
            const auto r1c2 = s32(slot.color_matrix.matrix_coeff12.Value());
            const auto r1c3 = s32(slot.color_matrix.matrix_coeff13.Value());
            const auto r2c0 = s32(slot.color_matrix.matrix_coeff20.Value());
            const auto r2c1 = s32(slot.color_matrix.matrix_coeff21.Value());
            const auto r2c2 = s32(slot.color_matrix.matrix_coeff22.Value());
            const auto r2c3 = s32(slot.color_matrix.matrix_coeff23.Value());
            const auto shift = s32(slot.color_matrix.matrix_r_shift.Value());
            const auto clamp_min = s32(slot.config.soft_clamp_low.Value());
            const auto clamp_max = s32(slot.config.soft_clamp_high.Value());
            auto MatMul = [&](const Pixel& in_pixel) -> std::tuple<s32, s32, s32, s32> {
                auto r = s32(in_pixel.r);
                auto g = s32(in_pixel.g);
                auto b = s32(in_pixel.b);
                r = in_pixel.r * r0c0 + in_pixel.g * r0c1 + in_pixel.b * r0c2;
                g = in_pixel.r * r1c0 + in_pixel.g * r1c1 + in_pixel.b * r1c2;
                b = in_pixel.r * r2c0 + in_pixel.g * r2c1 + in_pixel.b * r2c2;
                r >>= shift;
                g >>= shift;
                b >>= shift;
                r += r0c3;
                g += r1c3;
                b += r2c3;
                r >>= 8;
                g >>= 8;
                b >>= 8;
                return {r, g, b, s32(in_pixel.a)};
            };
            for (u32 y = source_top; y < source_bottom; y++) {
                const auto src{y * in_surface_width + source_left};
                const auto dst{y * out_surface_width + rect_left};
                for (u32 x = source_left; x < source_right; x++) {
                    auto [r, g, b, a] = MatMul(slot_surface[src + x]);
                    r = std::clamp(r, clamp_min, clamp_max);
                    g = std::clamp(g, clamp_min, clamp_max);
                    b = std::clamp(b, clamp_min, clamp_max);
                    a = std::clamp(a, clamp_min, clamp_max);
                    output_surface[dst + x] = {u16(r), u16(g), u16(b), u16(a)};
                }
            }
        }
    } else {
        auto const copy_width = (std::min)(source_right - source_left, rect_right - rect_left);
        for (u32 y = 0; y < work_height; y++) {
            auto const dst_line = (y + source_top) * out_surface_width;
            auto const src_line = (y + source_top) * in_surface_width;
            std::memcpy(&output_surface[dst_line + rect_left], &slot_surface[src_line + source_left], copy_width * sizeof(Pixel));
        }
    }
}

void Vic::WriteY8__V8U8_N420(const OutputSurfaceConfig& output_surface_config) noexcept {
    constexpr u32 BytesPerPixel = 1;

    auto surface_width{output_surface_config.out_surface_width + 1};
    auto surface_height{output_surface_config.out_surface_height + 1};
    auto const surface_stride{surface_width};

    auto const out_luma_width = output_surface_config.out_luma_width + 1;
    auto const out_luma_height = output_surface_config.out_luma_height + 1;
    auto const out_luma_stride = Common::AlignUp(out_luma_width * BytesPerPixel, 0x10);
    auto const out_luma_size = out_luma_height * out_luma_stride;

    auto const out_chroma_width = output_surface_config.out_chroma_width + 1;
    auto const out_chroma_height = output_surface_config.out_chroma_height + 1;
    auto const out_chroma_stride = Common::AlignUp(out_chroma_width * BytesPerPixel * 2, 0x10);
    auto const out_chroma_size = out_chroma_height * out_chroma_stride;

    surface_width = (std::min)(surface_width, out_luma_width);
    surface_height = (std::min)(surface_height, out_luma_height);

    auto Decode = [&](u8* out_luma, u8* out_chroma) {
        if (COMPILED_HAS_SSE41 && HasSSE41() && surface_width % 16 == 0) {
#if COMPILED_HAS_SSE41
            auto const luma_mask = _mm_set_epi16(0, 0, 0, -1, 0, 0, 0, -1);
            auto const sse_aligned_width = Common::AlignDown(surface_width, 16);
            for (u32 y = 0; y < surface_height; ++y) {
                auto const src = y * surface_stride;
                auto const dst_luma = y * out_luma_stride;
                auto const dst_chroma = (y / 2) * out_chroma_stride;
                u32 x = 0;
                for (; x < sse_aligned_width; x += 16) {
                    // clang-format off
                    _mm_prefetch((const char*)&output_surface[src + x + 16], _MM_HINT_T0);
                    _mm_prefetch((const char*)&output_surface[src + x + 24], _MM_HINT_T0);

                    auto pixel01 = _mm_load_si128((__m128i*)&output_surface[src + x + 0]);
                    auto pixel23 = _mm_load_si128((__m128i*)&output_surface[src + x + 2]);
                    auto pixel45 = _mm_load_si128((__m128i*)&output_surface[src + x + 4]);
                    auto pixel67 = _mm_load_si128((__m128i*)&output_surface[src + x + 6]);
                    auto pixel89 = _mm_load_si128((__m128i*)&output_surface[src + x + 8]);
                    auto pixel1011 = _mm_load_si128((__m128i*)&output_surface[src + x + 10]);
                    auto pixel1213 = _mm_load_si128((__m128i*)&output_surface[src + x + 12]);
                    auto pixel1415 = _mm_load_si128((__m128i*)&output_surface[src + x + 14]);

                    auto l01 = _mm_and_si128(pixel01, luma_mask);
                    auto l23 = _mm_and_si128(pixel23, luma_mask);
                    auto l45 = _mm_and_si128(pixel45, luma_mask);
                    auto l67 = _mm_and_si128(pixel67, luma_mask);
                    auto l89 = _mm_and_si128(pixel89, luma_mask);
                    auto l1011 = _mm_and_si128(pixel1011, luma_mask);
                    auto l1213 = _mm_and_si128(pixel1213, luma_mask);
                    auto l1415 = _mm_and_si128(pixel1415, luma_mask);

                    auto l0123 = _mm_packus_epi32(l01, l23);
                    auto l4567 = _mm_packus_epi32(l45, l67);
                    auto l891011 = _mm_packus_epi32(l89, l1011);
                    auto l12131415 = _mm_packus_epi32(l1213, l1415);

                    auto luma_lo = _mm_packus_epi32(l0123, l4567);
                    auto luma_hi = _mm_packus_epi32(l891011, l12131415);

                    luma_lo = _mm_srli_epi16(luma_lo, 2);
                    luma_hi = _mm_srli_epi16(luma_hi, 2);

                    auto luma = _mm_packus_epi16(luma_lo, luma_hi);

                    _mm_store_si128((__m128i*)&out_luma[dst_luma + x], luma);

                    if (y % 2 == 0) {

                        auto c01 = _mm_srli_si128(pixel01, 2);
                        auto c23 = _mm_srli_si128(pixel23, 2);
                        auto c45 = _mm_srli_si128(pixel45, 2);
                        auto c67 = _mm_srli_si128(pixel67, 2);
                        auto c89 = _mm_srli_si128(pixel89, 2);
                        auto c1011 = _mm_srli_si128(pixel1011, 2);
                        auto c1213 = _mm_srli_si128(pixel1213, 2);
                        auto c1415 = _mm_srli_si128(pixel1415, 2);

                        auto c0123 = _mm_unpacklo_epi32(c01, c23);
                        auto c4567 = _mm_unpacklo_epi32(c45, c67);
                        auto c891011 = _mm_unpacklo_epi32(c89, c1011);
                        auto c12131415 = _mm_unpacklo_epi32(c1213, c1415);

                        auto chroma_lo = _mm_unpacklo_epi64(c0123, c4567);
                        auto chroma_hi = _mm_unpacklo_epi64(c891011, c12131415);

                        chroma_lo = _mm_srli_epi16(chroma_lo, 2);
                        chroma_hi = _mm_srli_epi16(chroma_hi, 2);

                        auto chroma = _mm_packus_epi16(chroma_lo, chroma_hi);

                        _mm_store_si128((__m128i*)&out_chroma[dst_chroma + x + 0], chroma);
                    }

                    // clang-format on
                }

                auto const src_chroma = y * surface_stride;
                for (; x < surface_width; x += 2) {
                    out_luma[dst_luma + x + 0] = u8(output_surface[src + x + 0].r >> 2);
                    out_luma[dst_luma + x + 1] = u8(output_surface[src + x + 1].r >> 2);
                    out_chroma[dst_chroma + x + 0] = u8(output_surface[src_chroma + x].g >> 2);
                    out_chroma[dst_chroma + x + 1] = u8(output_surface[src_chroma + x].b >> 2);
                }
            }
#endif
        } else {
            for (size_t y = 0; y < surface_height; ++y) {
                auto const src_luma = y * surface_stride;
                auto const dst_luma = y * out_luma_stride;
                auto const src_chroma = y * surface_stride;
                auto const dst_chroma = (y / 2) * out_chroma_stride;
                for (size_t x = 0; x < surface_width; x += 2) {
                    out_luma[dst_luma + x + 0] = u8(output_surface[src_luma + x + 0].r >> 2);
                    out_luma[dst_luma + x + 1] = u8(output_surface[src_luma + x + 1].r >> 2);
                    out_chroma[dst_chroma + x + 0] = u8(output_surface[src_chroma + x].g >> 2);
                    out_chroma[dst_chroma + x + 1] = u8(output_surface[src_chroma + x].b >> 2);
                }
            }
        }
    };

    switch (output_surface_config.out_block_kind) {
    case BlkKind::Generic_16Bx2: {
        u32 const block_height = u32(output_surface_config.out_block_height);
        auto const out_luma_swizzle_size = Texture::CalculateSize(true, BytesPerPixel, out_luma_width, out_luma_height, 1, block_height, 0);
        auto const out_chroma_swizzle_size = Texture::CalculateSize(true, BytesPerPixel * 2, out_chroma_width, out_chroma_height, 1, block_height, 0);

        LOG_TRACE(HW_GPU, "Writing Y8__V8U8_N420 swizzled frame\n"
            "\tinput surface {}x{} stride {} size {:#x}\n"
            "\toutput   luma {}x{} stride {} size {:#x} block height {} swizzled size {:#x}\n",
            "\toutput chroma {}x{} stride {} size {:#x} block height {} swizzled size {:#x}",
            surface_width, surface_height, surface_stride * BytesPerPixel,
            surface_stride * surface_height * BytesPerPixel, out_luma_width, out_luma_height,
            out_luma_stride, out_luma_size, block_height, out_luma_swizzle_size, out_chroma_width,
            out_chroma_height, out_chroma_stride, out_chroma_size, block_height,
            out_chroma_swizzle_size);

        luma_scratch.resize_destructive(out_luma_size);
        chroma_scratch.resize_destructive(out_chroma_size);
        Decode(luma_scratch.data(), chroma_scratch.data());

        Tegra::Memory::GpuGuestMemoryScoped<u8, Core::Memory::GuestMemoryFlags::SafeWrite> out_luma(host1x.gmmu_manager, regs.output_surface.luma.Address(), out_luma_swizzle_size, &swizzle_scratch);
        Tegra::Memory::GpuGuestMemoryScoped<u8, Core::Memory::GuestMemoryFlags::SafeWrite> out_chroma(host1x.gmmu_manager, regs.output_surface.chroma_u.Address(), out_chroma_swizzle_size, &swizzle_scratch);
        if (block_height == 1) {
            SwizzleSurface(out_luma, out_luma_stride, luma_scratch, out_luma_stride, out_luma_height);
            SwizzleSurface(out_chroma, out_chroma_stride, chroma_scratch, out_chroma_stride, out_chroma_height);
        } else {
            Texture::SwizzleTexture(out_luma, luma_scratch, BytesPerPixel, out_luma_width, out_luma_height, 1, block_height, 0, 1);
            Texture::SwizzleTexture(out_chroma, chroma_scratch, BytesPerPixel, out_chroma_width, out_chroma_height, 1, block_height, 0, 1);
        }
    } break;
    case BlkKind::Pitch: {
        LOG_TRACE(HW_GPU, "Writing Y8__V8U8_N420 swizzled frame\n"
            "\tinput surface {}x{} stride {} size {:#x}\n"
            "\toutput   luma {}x{} stride {} size {:#x} block height {} swizzled size {:#x}\n",
            "\toutput chroma {}x{} stride {} size {:#x} block height {} swizzled size {:#x}",
            surface_width, surface_height, surface_stride * BytesPerPixel,
            surface_stride * surface_height * BytesPerPixel, out_luma_width, out_luma_height,
            out_luma_stride, out_luma_size, out_chroma_width, out_chroma_height, out_chroma_stride,
            out_chroma_size);

        luma_scratch.resize_destructive(out_luma_size);
        chroma_scratch.resize_destructive(out_chroma_size);
        Decode(luma_scratch.data(), chroma_scratch.data());
        host1x.gmmu_manager.WriteBlock(regs.output_surface.luma.Address(), luma_scratch.data(), out_luma_size);
        host1x.gmmu_manager.WriteBlock(regs.output_surface.chroma_u.Address(), chroma_scratch.data(), out_chroma_size);
    } break;
    default:
        UNREACHABLE();
        break;
    }
}

void Vic::WriteABGR(const OutputSurfaceConfig& output_surface_config, VideoPixelFormat format) noexcept {
    constexpr u32 BytesPerPixel = 4;

    auto surface_width = output_surface_config.out_surface_width + 1;
    auto surface_height = output_surface_config.out_surface_height + 1;
    auto const surface_stride = surface_width;

    auto const out_luma_width = output_surface_config.out_luma_width + 1;
    auto const out_luma_height = output_surface_config.out_luma_height + 1;
    auto const out_luma_stride = Common ::AlignUp(out_luma_width * BytesPerPixel, 0x10);
    auto const out_luma_size = out_luma_height * out_luma_stride;

    surface_width = (std::min)(surface_width, out_luma_width);
    surface_height = (std::min)(surface_height, out_luma_height);

    auto Decode = [&](u8* out, Pixel const* inp) {
        if (COMPILED_HAS_SSE41 && HasSSE41() && surface_width % 16 == 0) {
#if COMPILED_HAS_SSE41
            auto const sse_aligned_width = Common::AlignDown(surface_width, 16);
            for (u32 y = 0; y < surface_height; y++) {
                auto const src = y * surface_stride;
                auto const dst = y * out_luma_stride;
                u32 x = 0;
                for (; x < sse_aligned_width; x += 16) {
                    _mm_prefetch((const char*)&inp[src + x + 16], _MM_HINT_T0);
                    _mm_prefetch((const char*)&inp[src + x + 24], _MM_HINT_T0);

                    auto pixel01 = _mm_load_si128((__m128i*)&inp[src + x + 0]);
                    auto pixel23 = _mm_load_si128((__m128i*)&inp[src + x + 2]);
                    auto pixel45 = _mm_load_si128((__m128i*)&inp[src + x + 4]);
                    auto pixel67 = _mm_load_si128((__m128i*)&inp[src + x + 6]);
                    auto pixel89 = _mm_load_si128((__m128i*)&inp[src + x + 8]);
                    auto pixel1011 = _mm_load_si128((__m128i*)&inp[src + x + 10]);
                    auto pixel1213 = _mm_load_si128((__m128i*)&inp[src + x + 12]);
                    auto pixel1415 = _mm_load_si128((__m128i*)&inp[src + x + 14]);

                    pixel01 = _mm_srli_epi16(pixel01, 2);
                    pixel23 = _mm_srli_epi16(pixel23, 2);
                    pixel45 = _mm_srli_epi16(pixel45, 2);
                    pixel67 = _mm_srli_epi16(pixel67, 2);
                    pixel89 = _mm_srli_epi16(pixel89, 2);
                    pixel1011 = _mm_srli_epi16(pixel1011, 2);
                    pixel1213 = _mm_srli_epi16(pixel1213, 2);
                    pixel1415 = _mm_srli_epi16(pixel1415, 2);

                    auto pixels0_lo = _mm_packus_epi16(pixel01, pixel23);
                    auto pixels0_hi = _mm_packus_epi16(pixel45, pixel67);
                    auto pixels1_lo = _mm_packus_epi16(pixel89, pixel1011);
                    auto pixels1_hi = _mm_packus_epi16(pixel1213, pixel1415);

                    if (format == VideoPixelFormat::A8R8G8B8) {
                        auto const shuffle = _mm_set_epi8(15, 12, 13, 14, 11, 8, 9, 10, 7, 4, 5, 6, 3, 0, 1, 2);

                        pixels0_lo = _mm_shuffle_epi8(pixels0_lo, shuffle);
                        pixels0_hi = _mm_shuffle_epi8(pixels0_hi, shuffle);
                        pixels1_lo = _mm_shuffle_epi8(pixels1_lo, shuffle);
                        pixels1_hi = _mm_shuffle_epi8(pixels1_hi, shuffle);
                    }

                    _mm_store_si128((__m128i*)&out[dst + x * 4 + 0], pixels0_lo);
                    _mm_store_si128((__m128i*)&out[dst + x * 4 + 16], pixels0_hi);
                    _mm_store_si128((__m128i*)&out[dst + x * 4 + 32], pixels1_lo);
                    _mm_store_si128((__m128i*)&out[dst + x * 4 + 48], pixels1_hi);
                }
                for (; x < surface_width; x++) {
                    if (format == VideoPixelFormat::A8R8G8B8) {
                        out[dst + x * 4 + 0] = u8(inp[src + x].b >> 2);
                        out[dst + x * 4 + 1] = u8(inp[src + x].g >> 2);
                        out[dst + x * 4 + 2] = u8(inp[src + x].r >> 2);
                        out[dst + x * 4 + 3] = u8(inp[src + x].a >> 2);
                    } else {
                        out[dst + x * 4 + 0] = u8(inp[src + x].r >> 2);
                        out[dst + x * 4 + 1] = u8(inp[src + x].g >> 2);
                        out[dst + x * 4 + 2] = u8(inp[src + x].b >> 2);
                        out[dst + x * 4 + 3] = u8(inp[src + x].a >> 2);
                    }
                }
            }
#endif
        } else {
            for (size_t y = 0; y < surface_height; ++y) {
                auto const src = y * surface_stride, dst = y * out_luma_stride;
                for (size_t x = 0; x < surface_width; ++x) {
                    if(format == VideoPixelFormat::A8R8G8B8) {
                        out[dst + x * 4 + 0] = u8(inp[src + x].b >> 2);
                        out[dst + x * 4 + 1] = u8(inp[src + x].g >> 2);
                        out[dst + x * 4 + 2] = u8(inp[src + x].r >> 2);
                        out[dst + x * 4 + 3] = u8(inp[src + x].a >> 2);
                    } else {
                        out[dst + x * 4 + 0] = u8(inp[src + x].r >> 2);
                        out[dst + x * 4 + 1] = u8(inp[src + x].g >> 2);
                        out[dst + x * 4 + 2] = u8(inp[src + x].b >> 2);
                        out[dst + x * 4 + 3] = u8(inp[src + x].a >> 2);
                    }
                }
            }
        }
    };

    switch (output_surface_config.out_block_kind) {
    case BlkKind::Generic_16Bx2: {
        const u32 block_height = u32(output_surface_config.out_block_height);
        auto const out_swizzle_size = Texture::CalculateSize(true, BytesPerPixel, out_luma_width, out_luma_height, 1, block_height, 0);
        LOG_TRACE(HW_GPU, "Writing ABGR swizzled frame\n"
            "\tinput surface {}x{} stride {} size {:#x}\n"
            "\toutput surface {}x{} stride {} size {:#x} block height {} swizzled size {:#x}",
            surface_width, surface_height, surface_stride * BytesPerPixel,
            surface_stride * surface_height * BytesPerPixel, out_luma_width, out_luma_height,
            out_luma_stride, out_luma_size, block_height, out_swizzle_size);
        luma_scratch.resize_destructive(out_luma_size);
        Decode(luma_scratch.data(), output_surface.data());

        Tegra::Memory::GpuGuestMemoryScoped<u8, Core::Memory::GuestMemoryFlags::SafeWrite> out_luma(host1x.gmmu_manager, regs.output_surface.luma.Address(), out_swizzle_size, &swizzle_scratch);
        if (block_height == 1) {
            SwizzleSurface(out_luma, out_luma_stride, luma_scratch, out_luma_stride, out_luma_height);
        } else {
            Texture::SwizzleTexture(out_luma, luma_scratch, BytesPerPixel, out_luma_width, out_luma_height, 1, block_height, 0, 1);
        }
    } break;
    case BlkKind::Pitch: {
        LOG_TRACE(HW_GPU, "Writing ABGR pitch frame\n"
            "\tinput surface {}x{} stride {} size {:#x}"
            "\toutput surface {}x{} stride {} size {:#x}",
            surface_width, surface_height, surface_stride,
            surface_stride * surface_height * BytesPerPixel, out_luma_width, out_luma_height,
            out_luma_stride, out_luma_size);
        luma_scratch.resize_destructive(out_luma_size);
        Tegra::Memory::GpuGuestMemoryScoped<u8, Core::Memory::GuestMemoryFlags::SafeWrite> out_luma(host1x.gmmu_manager, regs.output_surface.luma.Address(), out_luma_size, &luma_scratch);
        Decode(out_luma.data(), output_surface.data());
    } break;
    default:
        UNREACHABLE();
        break;
    }
}

}
