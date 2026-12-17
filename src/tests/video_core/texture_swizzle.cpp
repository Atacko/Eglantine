// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


#include <array>
#include <cstring>
#include <random>
#include <span>
#include <type_traits>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/alignment.h"
#include "common/bit_util.h"
#include "common/div_ceil.h"
#include "video_core/textures/decoders.h"

TEST_CASE("Tiled subrect copies honor reversed pitched rows", "[video_core][texture_swizzle]") {
    using namespace Tegra::Texture;
    constexpr u32 width = 4;
    constexpr u32 height = 3;
    constexpr u32 pitch = 6;
    constexpr u8 padding = 0xaa;
    constexpr std::array<u8, 12> linear{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    constexpr std::array<u8, 16> flipped{9, 10, 11, 12, padding, padding,
                                         5, 6, 7, 8, padding, padding, 1, 2, 3, 4};
    std::vector<u8> tiled(CalculateSize(true, 1, width, height, 1, 0, 0));
    SwizzleSubrect(tiled, linear, 1, width, height, 1, 0, 0, width, height, 0, 0, width);
    std::array<u8, flipped.size()> output;
    output.fill(padding);
    UnswizzleSubrect(output, tiled, 1, width, height, 1, 0, 0, width, height, 0, 0, pitch,
                     false, 0, true);
    CHECK(output == flipped);

    SwizzleSubrect(tiled, flipped, 1, width, height, 1, 0, 0, width, height, 0, 0, pitch,
                   false, 0, true);
    std::array<u8, linear.size()> reloaded{};
    UnswizzleSubrect(reloaded, tiled, 1, width, height, 1, 0, 0, width, height, 0, 0, width);
    CHECK(reloaded == linear);
}

TEST_CASE("Tiled subrect copies start at the requested volume slice", "[video_core][texture_swizzle]") {
    using namespace Tegra::Texture;
    constexpr u32 width = 8;
    constexpr u32 height = 8;
    constexpr u32 depth = 4;
    constexpr u32 block_depth = 1;
    std::array<u8, width * height * depth> volume{};
    std::array<u8, width * height> slice;
    slice.fill(0x9a);
    std::vector<u8> tiled(CalculateSize(true, 1, width, height, depth, 0, block_depth));

    SwizzleSubrect(tiled, slice, 1, width, height, depth, 0, 0, width, height, 0, block_depth,
                   width, false, 0, false, 3);
    SwizzleSubrect(tiled, slice, 1, width, height, depth, 0, 0, width, height, 0, block_depth,
                   width, false, 0, false, 1);
    UnswizzleTexture(volume, tiled, 1, width, height, depth, 0, block_depth);
    CHECK(std::ranges::equal(std::span{volume}.subspan(width * height, slice.size()), slice));
    CHECK(std::ranges::equal(std::span{volume}.subspan(3 * width * height, slice.size()), slice));
    CHECK(volume[0] == 0);
    CHECK(volume[2 * width * height] == 0);

    slice.fill(0);
    UnswizzleSubrect(slice, tiled, 1, width, height, depth, 0, 0, width, height, 0, block_depth,
                     width, false, 0, false, 3);
    CHECK(std::ranges::all_of(slice, [](u8 value) { return value == 0x9a; }));
}

TEST_CASE("Tiled subrect runs match full texture copies", "[video_core][texture_swizzle]") {
    using namespace Tegra::Texture;
    constexpr u32 width = 64;
    constexpr u32 height = 17;
    constexpr u32 start_y = 5;
    constexpr u32 rows = 9;
    constexpr u32 columns = 49;
    constexpr u32 block_height = 1;
    constexpr u8 padding = 0xaa;

    for (const u32 bpp : {1U, 2U, 4U, 8U, 16U}) {
        const u32 pitch = columns * bpp + 5;
        const size_t tiled_size = CalculateSize(true, bpp, width, height, 1, block_height, 0);
        for (const bool native_tiling : {false, true}) {
            std::vector<u8> full_linear(width * height * bpp);
            for (size_t byte = 0; byte < full_linear.size(); ++byte) {
                full_linear[byte] = static_cast<u8>(byte * 73 + byte / 256);
            }
            std::vector<u8> full_tiled(tiled_size, padding);
            SwizzleTexture(full_tiled, full_linear, bpp, width, height, 1, block_height, 0, 0,
                           native_tiling);

            for (const u32 start_x : {0U, 3U}) {
                CAPTURE(bpp, native_tiling, start_x);
                std::vector<u8> expected_region(pitch * rows, padding);
                std::vector<u8> expected_linear(full_linear.size(), padding);
                for (u32 row = 0; row < rows; ++row) {
                    const u32 full_offset = ((start_y + row) * width + start_x) * bpp;
                    std::memcpy(expected_region.data() + row * pitch,
                                full_linear.data() + full_offset, columns * bpp);
                    std::memcpy(expected_linear.data() + full_offset,
                                full_linear.data() + full_offset, columns * bpp);
                }

                std::vector<u8> region(pitch * rows, padding);
                UnswizzleSubrect(region, full_tiled, bpp, width, height, 1, start_x, start_y,
                                 columns, rows, block_height, 0, pitch, native_tiling);
                CHECK(region == expected_region);

                std::vector<u8> tiled(tiled_size, padding);
                std::vector<u8> expected_tiled(tiled_size, padding);
                SwizzleSubrect(tiled, region, bpp, width, height, 1, start_x, start_y, columns, rows,
                               block_height, 0, pitch, native_tiling);
                SwizzleTexture(expected_tiled, expected_linear, bpp, width, height, 1, block_height,
                               0, 0, native_tiling);
                CHECK(tiled == expected_tiled);
            }
        }
    }
}

namespace {

using namespace Tegra::Texture;

constexpr u32 OriginX = 0;
constexpr u32 OriginY = 0;
constexpr u32 OriginZ = 0;

constexpr u32 NativeGobOffset(u32 offset, bool native_tiling) {
    if (!native_tiling) {
        return offset;
    }
    const u32 difference = ((offset >> 5) ^ (offset >> 6)) & 1;
    return offset ^ (difference << 5) ^ (difference << 6);
}

template <u32 mask>
constexpr u32 Pdep(u32 value) {
    u32 result = 0;
    u32 m = mask;
    for (u32 bit = 1; m; bit += bit) {
        if (value & bit) {
            result |= m & (~m + 1);
        }
        m &= m - 1;
    }
    return result;
}

template <u32 mask, u32 incr_amount>
void IncrPdep(u32& value) {
    static constexpr u32 swizzled_incr = Pdep<mask>(incr_amount);
    value = ((value | ~mask) + swizzled_incr) & mask;
}

template <bool TO_LINEAR, u32 BYTES_PER_PIXEL>
void ReferenceImpl(std::span<u8> output, std::span<const u8> input, u32 width, u32 height,
                   u32 depth, u32 block_height, u32 block_depth, u32 stride,
                   bool native_tiling) {
    const u32 pitch = width * BYTES_PER_PIXEL;
    const u32 gobs_in_x = Common::DivCeilLog2(stride, GOB_SIZE_X_SHIFT);
    const u32 block_size = gobs_in_x << (GOB_SIZE_SHIFT + block_height + block_depth);
    const u32 slice_size =
        Common::DivCeilLog2(height, block_height + GOB_SIZE_Y_SHIFT) * block_size;
    const u32 block_height_mask = (1U << block_height) - 1;
    const u32 block_depth_mask = (1U << block_depth) - 1;
    const u32 x_shift = GOB_SIZE_SHIFT + block_height + block_depth;

    for (u32 slice = 0; slice < depth; ++slice) {
        const u32 z = slice + OriginZ;
        const u32 offset_z = (z >> block_depth) * slice_size +
                             ((z & block_depth_mask) << (GOB_SIZE_SHIFT + block_height));
        for (u32 line = 0; line < height; ++line) {
            const u32 y = line + OriginY;
            const u32 swizzled_y = Pdep<SWIZZLE_Y_BITS>(y);
            const u32 block_y = y >> GOB_SIZE_Y_SHIFT;
            const u32 offset_y = (block_y >> block_height) * block_size +
                                 ((block_y & block_height_mask) << GOB_SIZE_SHIFT);
            u32 swizzled_x = Pdep<SWIZZLE_X_BITS>(OriginX * BYTES_PER_PIXEL);
            for (u32 column = 0; column < width;
                 ++column, IncrPdep<SWIZZLE_X_BITS, BYTES_PER_PIXEL>(swizzled_x)) {
                const u32 x = (column + OriginX) * BYTES_PER_PIXEL;
                const u32 offset_x = (x >> GOB_SIZE_X_SHIFT) << x_shift;
                const u32 swizzled_offset = NativeGobOffset(
                    offset_z + offset_y + offset_x + (swizzled_x | swizzled_y), native_tiling);
                const u32 unswizzled_offset =
                    slice * pitch * height + line * pitch + column * BYTES_PER_PIXEL;
                u8* const dst = &output[TO_LINEAR ? swizzled_offset : unswizzled_offset];
                const u8* const src = &input[TO_LINEAR ? unswizzled_offset : swizzled_offset];
                std::memcpy(dst, src, BYTES_PER_PIXEL);
            }
        }
    }
}

template <bool TO_LINEAR>
void ReferenceSwizzle(std::span<u8> output, std::span<const u8> input, u32 bytes_per_pixel,
                      u32 width, u32 height, u32 depth, u32 block_height, u32 block_depth,
                      u32 stride_alignment, bool native_tiling) {
    const u32 stride = Common::AlignUpLog2(width, stride_alignment) * bytes_per_pixel;
    const u32 new_bpp = (std::min)(4U, static_cast<u32>(std::countr_zero(width * bytes_per_pixel)));
    const u32 normalised_width = (width * bytes_per_pixel) >> new_bpp;
    const u32 normalised_bpp = 1U << new_bpp;
    const auto run = [&](auto bpp_tag) {
        ReferenceImpl<TO_LINEAR, decltype(bpp_tag)::value>(output, input, normalised_width, height,
                                                          depth, block_height, block_depth, stride,
                                                          native_tiling);
    };
    switch (normalised_bpp) {
    case 1:
        run(std::integral_constant<u32, 1>{});
        break;
    case 2:
        run(std::integral_constant<u32, 2>{});
        break;
    case 4:
        run(std::integral_constant<u32, 4>{});
        break;
    case 8:
        run(std::integral_constant<u32, 8>{});
        break;
    default:
        run(std::integral_constant<u32, 16>{});
        break;
    }
}

struct Shape {
    u32 bytes_per_pixel;
    u32 width;
    u32 height;
    u32 depth;
    u32 block_height;
    u32 block_depth;
    u32 stride_alignment;
    bool native_tiling;
};

std::vector<u8> RandomBytes(size_t size, u32 seed) {
    std::mt19937 rng{seed};
    std::vector<u8> bytes(size);
    for (u8& byte : bytes) {
        byte = static_cast<u8>(rng() & 0xff);
    }
    return bytes;
}

void CheckShape(const Shape& shape, u32 seed) {
    const size_t linear = static_cast<size_t>(shape.width) * shape.height * shape.depth *
                          shape.bytes_per_pixel;
    const size_t tiled = CalculateSize(true, shape.bytes_per_pixel, shape.width, shape.height,
                                       shape.depth, shape.block_height, shape.block_depth);
    constexpr size_t Slack = size_t{1} << 20;
    const std::vector<u8> tiled_in = RandomBytes(tiled + Slack, seed);

    std::vector<u8> got_linear(linear + Slack, 0);
    std::vector<u8> want_linear(linear + Slack, 0);
    UnswizzleTexture(got_linear, tiled_in, shape.bytes_per_pixel, shape.width, shape.height,
                     shape.depth, shape.block_height, shape.block_depth, shape.stride_alignment,
                     shape.native_tiling);
    ReferenceSwizzle<false>(want_linear, tiled_in, shape.bytes_per_pixel, shape.width, shape.height,
                            shape.depth, shape.block_height, shape.block_depth,
                            shape.stride_alignment, shape.native_tiling);
    REQUIRE(memcmp(got_linear.data(), want_linear.data(), want_linear.size()) == 0);

    const std::vector<u8> linear_in = RandomBytes(linear + Slack, seed + 1);
    std::vector<u8> got_tiled(tiled + Slack, 0);
    std::vector<u8> want_tiled(tiled + Slack, 0);
    SwizzleTexture(got_tiled, linear_in, shape.bytes_per_pixel, shape.width, shape.height,
                   shape.depth, shape.block_height, shape.block_depth, shape.stride_alignment,
                   shape.native_tiling);
    ReferenceSwizzle<true>(want_tiled, linear_in, shape.bytes_per_pixel, shape.width, shape.height,
                           shape.depth, shape.block_height, shape.block_depth,
                           shape.stride_alignment, shape.native_tiling);
    REQUIRE(memcmp(got_tiled.data(), want_tiled.data(), want_tiled.size()) == 0);
}

}

TEST_CASE("Texture swizzle matches the per-pixel reference", "[video_core][textures]") {
    u32 seed = 0;
    for (const u32 bpp : {1U, 2U, 3U, 4U, 6U, 8U, 12U, 16U}) {
        for (const u32 width : {16U, 32U, 64U, 100U, 320U}) {
            for (const u32 height : {1U, 8U, 17U}) {
                for (const u32 block_height : {0U, 4U}) {
                    for (const bool native_tiling : {false, true}) {
                        for (const u32 depth : {1U, 2U}) {
                            for (const u32 stride_alignment : {1U, 3U}) {
                                CheckShape({bpp, width, height, depth, block_height, 0,
                                            stride_alignment, native_tiling},
                                           seed++);
                            }
                        }
                    }
                }
            }
        }
    }
}

TEST_CASE("Texture swizzle round-trips", "[video_core][textures]") {
    for (const u32 bpp : {1U, 2U, 4U, 8U}) {
        for (const u32 width : {64U, 1576U}) {
            constexpr u32 height = 24;
            const size_t linear = static_cast<size_t>(width) * height * bpp;
            const size_t tiled = CalculateSize(true, bpp, width, height, 1, 4, 0);
            const std::vector<u8> original = RandomBytes(linear, width + bpp);

            std::vector<u8> tiled_bytes(tiled + GOB_SIZE, 0);
            std::vector<u8> linear_bytes(linear, 0);
            SwizzleTexture(tiled_bytes, original, bpp, width, height, 1, 4, 0, 1, false);
            UnswizzleTexture(linear_bytes, tiled_bytes, bpp, width, height, 1, 4, 0, 1, false);

            REQUIRE(memcmp(linear_bytes.data(), original.data(), linear) == 0);
        }
    }
}
