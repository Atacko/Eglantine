#version 460 core

// Area sampling based on the public-domain filter by Sam Belliveau and Filippo Tarpini.

layout(location = 0) in vec2 frag_tex_coord;
layout(location = 0) out vec4 color;
layout(binding = 0) uniform sampler2D color_texture;

#ifdef VULKAN
layout(location = 1) flat in vec4 frag_crop;
#endif

float PixelCoverage(float start, float end, float pixel) {
    return clamp(end - pixel, 0.0, 1.0) - clamp(start - pixel, 0.0, 1.0);
}

// Adjacent texels can share one bilinear sample at their weighted centre.
vec2 SamplePair(float start, float end, float pixel, int count) {
    float first = PixelCoverage(start, end, pixel);
    float second = count > 1 ? PixelCoverage(start, end, pixel + 1.0) : 0.0;
    float weight = first + second;
    return vec2(pixel + 0.5 + second / weight, weight);
}

void main() {
    vec2 image_size = vec2(textureSize(color_texture, 0));
    vec2 centre = frag_tex_coord * image_size;
    vec2 half_size = (abs(dFdx(centre)) + abs(dFdy(centre))) * 0.5;
    vec2 lower = vec2(0.0);
    vec2 upper = image_size;
#ifdef VULKAN
    lower = clamp(min(frag_crop.xy, frag_crop.zw) * image_size, lower, upper);
    upper = clamp(max(frag_crop.xy, frag_crop.zw) * image_size, lower, upper);
#endif
    vec2 start = max(centre - half_size, lower);
    vec2 end = min(centre + half_size, upper);
    if (any(lessThanEqual(end, start))) {
        color = textureLod(color_texture, frag_tex_coord, 0.0);
        return;
    }
    ivec2 first = ivec2(floor(start));
    ivec2 last = ivec2(ceil(end));
    vec4 sum = vec4(0.0);
    for (int y = first.y; y < last.y; y += 2) {
        vec2 row = SamplePair(start.y, end.y, float(y), last.y - y);
        for (int x = first.x; x < last.x; x += 2) {
            vec2 column = SamplePair(start.x, end.x, float(x), last.x - x);
            sum += textureLod(color_texture, vec2(column.x, row.x) / image_size, 0.0) *
                   (column.y * row.y);
        }
    }
    color = sum / ((end.x - start.x) * (end.y - start.y));
}
