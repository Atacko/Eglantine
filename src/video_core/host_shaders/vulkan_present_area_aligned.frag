// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#version 460 core

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D color_texture;

void main() {
    vec2 image_size = vec2(textureSize(color_texture, 0));
    vec2 footprint = (abs(dFdx(frag_tex_coord)) + abs(dFdy(frag_tex_coord))) * image_size;
    // The replay selects this pass only for exact 1:1, 2:1 and 4:1 integer crop ratios.
    // A linear sample covers one or two texels. A 4:1 axis combines two adjacent pairs.
    bool wide = footprint.x > 3.0;
    bool tall = footprint.y > 3.0;
    vec2 dx = vec2(1.0 / image_size.x, 0.0);
    vec2 dy = vec2(0.0, 1.0 / image_size.y);
    if (wide && tall) {
        color = (textureLod(color_texture, frag_tex_coord - dx - dy, 0.0) +
                 textureLod(color_texture, frag_tex_coord + dx - dy, 0.0) +
                 textureLod(color_texture, frag_tex_coord - dx + dy, 0.0) +
                 textureLod(color_texture, frag_tex_coord + dx + dy, 0.0)) * 0.25;
    } else if (wide || tall) {
        vec2 offset = wide ? dx : dy;
        color = (textureLod(color_texture, frag_tex_coord - offset, 0.0) +
                 textureLod(color_texture, frag_tex_coord + offset, 0.0)) * 0.5;
    } else {
        color = textureLod(color_texture, frag_tex_coord, 0.0);
    }
}
