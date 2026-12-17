// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout(binding = 0) uniform sampler2D tex;

layout(location = 0) in vec2 texcoord;
layout(location = 0) out vec4 color;

#ifdef VULKAN
layout(constant_id = 0) const uint alpha_compare = 7;
layout(constant_id = 1) const uint alpha_reference_bits = 0;

bool AlphaPasses(float alpha, float reference) {
    switch (alpha_compare) {
    case 0: return false;
    case 1: return alpha < reference;
    case 2: return alpha == reference;
    case 3: return alpha <= reference;
    case 4: return alpha > reference;
    case 5: return alpha != reference;
    case 6: return alpha >= reference;
    default: return true;
    }
}
#endif

void main() {
    color = textureLod(tex, texcoord, 0);
#ifdef VULKAN
    if (!AlphaPasses(color.a, uintBitsToFloat(alpha_reference_bits))) {
        discard;
    }
#endif
}
