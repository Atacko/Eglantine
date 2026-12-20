// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


#version 450

layout(binding = 0) uniform sampler2D input_color;
layout(binding = 1) uniform sampler2D motion_vectors;
layout(binding = 2) uniform sampler2D history;
layout(binding = 3, rgba16f) uniform writeonly image2D next_history;

layout(push_constant) uniform PushConstants {
    layout(offset = 16) vec2 jitter;
    vec2 motion_scale;
    float current_weight;
    float kernel_scale;
    float clip_width;
    float clip_motion;
    float kernel_motion;
};

layout(location = 0) in vec2 texcoord;
layout(location = 0) out vec4 color;


vec3 Compress(vec3 c) {
    return c / (1.0 + max(max(c.r, c.g), c.b));
}

vec3 Expand(vec3 c) {
    c = clamp(c, vec3(0.0), vec3(1.0 - 1.0 / 65504.0));
    return c / (1.0 - max(max(c.r, c.g), c.b));
}

vec3 RgbToYCoCg(vec3 c) {
    return vec3(dot(c, vec3(0.25, 0.5, 0.25)), dot(c, vec3(0.5, 0.0, -0.5)),
                dot(c, vec3(-0.25, 0.5, -0.25)));
}

vec3 YCoCgToRgb(vec3 c) {
    return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

vec3 ClipToBox(vec3 value, vec3 low, vec3 high) {
    const vec3 center = 0.5 * (low + high);
    const vec3 extent = 0.5 * (high - low) + 1.0 / 65504.0;
    const vec3 offset = value - center;
    const vec3 units = abs(offset / extent);
    const float largest = max(units.x, max(units.y, units.z));
    return largest > 1.0 ? center + offset / largest : value;
}

vec3 SampleHistory(vec2 position) {
    const vec2 texel1 = floor(position - 0.5) + 0.5;
    const vec2 f = position - texel1;
    const vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const vec2 w3 = f * f * (-0.5 + 0.5 * f);
    const vec2 w12 = w1 + w2;
    const vec2 texel0 = texel1 - 1.0;
    const vec2 texel3 = texel1 + 2.0;
    const vec2 texel12 = texel1 + w2 / w12;
    vec3 sum = texture(history, vec2(texel12.x, texel0.y)).rgb * (w12.x * w0.y);
    sum += texture(history, vec2(texel0.x, texel12.y)).rgb * (w0.x * w12.y);
    sum += texture(history, texel12).rgb * (w12.x * w12.y);
    sum += texture(history, vec2(texel3.x, texel12.y)).rgb * (w3.x * w12.y);
    sum += texture(history, vec2(texel12.x, texel3.y)).rgb * (w12.x * w3.y);
    const float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / weight, vec3(0.0));
}

void main() {
    const ivec2 input_size = textureSize(input_color, 0);
    const ivec2 motion_size = textureSize(motion_vectors, 0);
    const vec2 target = texcoord * vec2(input_size);
    const ivec2 nearest = ivec2(floor(target + jitter));

    vec2 motion = vec2(0.0);
    float longest = -1.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const ivec2 input_texel = clamp(nearest + ivec2(x, y), ivec2(0), input_size - 1);
            const ivec2 texel = clamp(ivec2((vec2(input_texel) + 0.5) * vec2(motion_size) /
                                            vec2(input_size)),
                                      ivec2(0), motion_size - 1);
            const vec2 candidate = texelFetch(motion_vectors, texel, 0).rg;
            const float length_squared = dot(candidate, candidate);
            if (length_squared > longest) {
                longest = length_squared;
                motion = candidate;
            }
        }
    }
    const vec2 previous = texcoord + motion * motion_scale;
    const vec2 history_position = previous * vec2(textureSize(history, 0));
    const float moved = smoothstep(0.02, 0.25, length(motion * motion_scale * vec2(textureSize(history, 0))));
    const float moving = max(moved, texture(history, history_position).a);
    const float kernel = mix(kernel_scale, kernel_motion, moving);
    const float clip = mix(clip_width, clip_motion, moving);

    vec3 filtered = vec3(0.0);
    float total_weight = 0.0;
    float nearest_weight = 0.0;
    vec3 sum = vec3(0.0);
    vec3 squares = vec3(0.0);
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            const ivec2 texel = clamp(nearest + ivec2(x, y), ivec2(0), input_size - 1);
            const vec3 sample_color = RgbToYCoCg(Compress(texelFetch(input_color, texel, 0).rgb));
            const vec2 distance = (vec2(texel) + 0.5 - jitter - target) * kernel;
            const float weight = exp(-2.29 * dot(distance, distance));
            filtered += sample_color * weight;
            total_weight += weight;
            nearest_weight = max(nearest_weight, weight);
            sum += sample_color;
            squares += sample_color * sample_color;
        }
    }
    const vec3 current = filtered / max(total_weight, 1e-6);
    const vec3 mean = sum / 9.0;
    const vec3 deviation = sqrt(max(squares / 9.0 - mean * mean, vec3(0.0)));
    const vec3 low = mean - clip * deviation;
    const vec3 high = mean + clip * deviation;

    float weight = current_weight * nearest_weight;
    vec3 result = current;
    float remembered = max(moved, 0.85 * moving);
    if (current_weight >= 1.0 || any(lessThan(previous, vec2(0.0))) ||
        any(greaterThan(previous, vec2(1.0)))) {
        vec3 wide = vec3(0.0);
        float wide_total = 0.0;
        for (int y = -1; y <= 1; ++y) {
            for (int x = -1; x <= 1; ++x) {
                const ivec2 texel = clamp(nearest + ivec2(x, y), ivec2(0), input_size - 1);
                const vec2 distance = vec2(texel) + 0.5 - jitter - target;
                const float wide_weight = exp(-2.29 * dot(distance, distance));
                wide += RgbToYCoCg(Compress(texelFetch(input_color, texel, 0).rgb)) * wide_weight;
                wide_total += wide_weight;
            }
        }
        result = wide / wide_total;
        remembered = 1.0;
    } else {
        const vec3 unclipped = RgbToYCoCg(Compress(SampleHistory(history_position)));
        const vec3 past = ClipToBox(unclipped, low, high);
        result = mix(past, current, weight);
        const vec3 extent = 0.5 * (high - low) + 1.0 / 65504.0;
        const vec3 units = abs(unclipped - 0.5 * (low + high)) / extent;
        remembered = max(remembered, smoothstep(1.25, 2.5, max(units.x, max(units.y, units.z))));
    }
    color = vec4(Expand(YCoCgToRgb(result)), 1.0);
    imageStore(next_history, ivec2(gl_FragCoord.xy), vec4(color.rgb, remembered));
}
