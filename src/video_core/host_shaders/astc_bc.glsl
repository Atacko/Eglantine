// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


uint px[16];
bool any_transparent;

uvec4 AstcBlock(uint ax, uint ay, uint z) {
    const uvec2 pos = uvec2(ax << 4u, ay);
    uint swizzle = ((pos.x & 32u) << 3u) | ((pos.y & 6u) << 5u) | ((pos.x & 16u) << 1u) |
                   ((pos.y & 1u) << 4u) | (pos.x & 15u);
    if (native_tiling != 0u) {
        const uint difference = ((swizzle >> 5u) ^ (swizzle >> 6u)) & 1u;
        swizzle ^= (difference << 5u) | (difference << 6u);
    }
    const uint block_y = pos.y >> 3u;
    uint offset = 0u;
    offset += z * layer_stride;
    offset += (block_y >> block_height) * block_size;
    offset += (block_y & block_height_mask) << 9u;
    offset += (pos.x >> 6u) << x_shift;
    offset += swizzle;
#ifdef NVN_ASTC
    offset += in_offset * 16u;
#endif
    return astc_data[offset / 16u];
}

vec4 UnpackTexel(uint word) {
#ifdef NVN_ASTC
    const vec4 value = vec4(uvec4(word & 0xFFu, (word >> 8u) & 0xFFu, (word >> 16u) & 0xFFu, word >> 24u));
    precise vec4 result = value * (1.0 / 256.0) + value * (1.0 / 65280.0);
    return result;
#else
    return vec4(uvec4(word & 0xFFu, (word >> 8u) & 0xFFu, (word >> 16u) & 0xFFu, word >> 24u)) /
           255.0;
#endif
}

vec4 Texel(int i) {
    return UnpackTexel(px[i]);
}

void Bounds(uint bx, uint by, out uint x0, out uint y0, out uint x1, out uint y1) {
    x0 = bx * 4u;
    y0 = by * 4u;
    x1 = min(x0 + 3u, width - 1u);
    y1 = min(y0 + 3u, height - 1u);
}

uint InsideMask(uint bx, uint by) {
    const uvec2 inside =
        uvec2(clamp(ivec2(width, height) - ivec2(bx * 4u, by * 4u), ivec2(0), ivec2(4)));
    const uint row = (1u << inside.x) - 1u;
    return row * (((1u << (4u * inside.y)) - 1u) / 15u);
}

layout(constant_id = 0) const uint ASTC_BC_KIND = MODE_BC1;
layout(constant_id = 1) const uint ASTC_BC_REFINE = 0u;

void Store(uint cx, uint cy, uint bx, uint by, uint z) {
    const uint at = (z * cy + by) * cx + bx;
#ifdef NVN_ASTC
    const uint kind = bc_mode;
    const bool refine = false;
#else
    const uint kind = ASTC_BC_KIND;
    const bool refine = ASTC_BC_REFINE != 0u;
#endif
    const uint real = InsideMask(bx, by);
    if (kind == MODE_BC3) {
        out_blocks[out_offset + at * 2u] = EncodeAlpha();
        out_blocks[out_offset + at * 2u + 1u] =
            refine ? EncodeColorRefined(real) : EncodeColor(false);
    } else if (kind == MODE_BC4) {
        out_blocks[out_offset + at] = EncodeRed();
    } else if (kind == MODE_BC5) {
        out_blocks[out_offset + at * 2u] = EncodeRed();
        out_blocks[out_offset + at * 2u + 1u] = EncodeAlpha();
    } else {
        const bool punch_through = kind != MODE_BC1_OPAQUE && any_transparent;
        out_blocks[out_offset + at] = refine && !punch_through
                                          ? EncodeColorRefined(real)
                                          : EncodeColor(punch_through);
    }
}

void LoadBlock(uint bx, uint by, uint z) {
    uint x0, y0, x1, y1;
    Bounds(bx, by, x0, y0, x1, y1);
    any_transparent = false;
    if (((block_w | block_h) & 3u) == 0u) {
        const uint ax = (x0 * recip_w) >> 18u;
        const uint ay = (y0 * recip_h) >> 18u;
        const uint left = ax * block_w;
        const uint top = ay * block_h;
        blk = AstcBlock(ax, ay, z);
        DecodeBlock();
        for (uint k = 0u; k < 16u; k++) {
            const uint i = min(x0 + (k & 3u), x1) - left;
            const uint j = min(y0 + (k >> 2u), y1) - top;
            px[k] = SlotTexel(0u, i, j, infill_ds, infill_dt);
            any_transparent = any_transparent || (px[k] >> 24u) < 128u;
        }
        return;
    }
    const uint ax0 = (x0 * recip_w) >> 18u;
    const uint ax1 = (x1 * recip_w) >> 18u;
    const uint ay0 = (y0 * recip_h) >> 18u;
    const uint ay1 = (y1 * recip_h) >> 18u;
    for (uint ay = ay0; ay <= ay1; ay++) {
        for (uint ax = ax0; ax <= ax1; ax++) {
            blk = AstcBlock(ax, ay, z);
            DecodeBlock();
            const uint left = ax * block_w;
            const uint top = ay * block_h;
            for (uint k = 0u; k < 16u; k++) {
                const uint i = min(x0 + (k & 3u), x1) - left;
                const uint j = min(y0 + (k >> 2u), y1) - top;
                if (i < block_w && j < block_h) {
                    px[k] = SlotTexel(0u, i, j, infill_ds, infill_dt);
                    any_transparent = any_transparent || (px[k] >> 24u) < 128u;
                }
            }
        }
    }
}

void PerAstcBlock(uint cx, uint cy) {
#ifdef NVN_ASTC
    const uint ax = block_position.x;
    const uint ay = block_position.y;
#else
    const uint ax = gl_GlobalInvocationID.x;
    const uint ay = gl_GlobalInvocationID.y;
#endif
    const uint z = gl_WorkGroupID.z;
    if (ax >= blocks_x || ay >= blocks_y) {
        return;
    }
    blk = AstcBlock(ax, ay, z);
    DecodeBlock();
    const uint sw = block_w >> 2u;
    const uint sh = block_h >> 2u;
    const uint left = ax * block_w;
    const uint top = ay * block_h;
    for (uint sy = 0u; sy < sh; sy++) {
        for (uint sx = 0u; sx < sw; sx++) {
            const uint bx = ax * sw + sx;
            const uint by = ay * sh + sy;
            if (bx >= cx || by >= cy) {
                continue;
            }
            uint x0, y0, x1, y1;
            Bounds(bx, by, x0, y0, x1, y1);
            any_transparent = false;
            for (uint k = 0u; k < 16u; k++) {
                const uint i = min(x0 + (k & 3u), x1) - left;
                const uint j = min(y0 + (k >> 2u), y1) - top;
                px[k] = SlotTexel(0u, i, j, infill_ds, infill_dt);
                any_transparent = any_transparent || (px[k] >> 24u) < 128u;
            }
            Store(cx, cy, bx, by, z);
        }
    }
}

void main() {
#ifdef NVN_ASTC
    block_position = gl_GlobalInvocationID.xy;
    width = base_width;
    height = base_height;
    blocks_x = base_blocks_x;
    blocks_y = base_blocks_y;
    in_offset = 0u;
    out_offset = base_out_offset;
    if (mip_count > 1u) {
        const uint mip = gl_WorkGroupID.y;
        if (mip != 0u) {
            width = max(1u, base_width >> mip);
            height = max(1u, base_height >> mip);
            blocks_x = (width + block_w - 1u) / block_w;
            blocks_y = (height + block_h - 1u) / block_h;
            const uvec2 offsets = mip_offsets[mip - 1u];
            in_offset = offsets.x;
            out_offset += offsets.y;
        }
        const bool whole = ((block_w | block_h) & 3u) == 0u;
        const uint columns = whole ? blocks_x : ((width + 3u) >> 2u);
        block_position = uvec2(gl_LocalInvocationIndex % columns, gl_LocalInvocationIndex / columns);
    }
#endif
    const uint cx = (width + 3u) >> 2u;
    const uint cy = (height + 3u) >> 2u;
    if (((block_w | block_h) & 3u) == 0u) {
        PerAstcBlock(cx, cy);
        return;
    }
#ifdef NVN_ASTC
    const uint bx = block_position.x;
    const uint by = block_position.y;
#else
    const uint bx = gl_GlobalInvocationID.x;
    const uint by = gl_GlobalInvocationID.y;
#endif
    const uint z = gl_WorkGroupID.z;
    if (bx >= cx || by >= cy) {
        return;
    }
    LoadBlock(bx, by, z);
    Store(cx, cy, bx, by, z);
}
