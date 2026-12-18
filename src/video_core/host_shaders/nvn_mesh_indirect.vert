// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#version 450


layout(std430, binding = 0) readonly buffer Source {
    uint source[];
};

layout(std430, binding = 1) writeonly buffer Destination {
    uint destination[];
};

layout(std430, binding = 2) writeonly buffer DrawParameters {
    uvec4 parameters[];
};

layout(push_constant) uniform PushConstants {
    uint first_word;
    uint stride_words;
    uint draws;
    uint dimensions;
    uint max_groups;
} pc;

void main() {
    gl_Position = vec4(0.0);
    const uint draw = gl_VertexIndex;
    if (draw >= pc.draws) {
        return;
    }
    const uint base = pc.first_word + draw * pc.stride_words;
    const uint x = source[base];
    uint count = x;
    if (pc.dimensions == 3u) {
        const uint y = source[base + 1u];
        const uint z = source[base + 2u];
        count = 0u;
        if (y != 0u && z != 0u && x <= pc.max_groups / y / z) {
            count = x * y * z;
        }
        parameters[draw] = uvec4(0u, x, y, z);
    } else {
        parameters[draw] = uvec4(source[base + 1u], x, 1u, 1u);
    }
    const uint active_count = count <= pc.max_groups ? count : 0u;
    destination[draw * 3u] = active_count;
    destination[draw * 3u + 1u] = active_count > 0u ? 1u : 0u;
    destination[draw * 3u + 2u] = active_count > 0u ? 1u : 0u;
}
