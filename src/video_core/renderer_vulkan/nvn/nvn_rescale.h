// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later


#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <set>
#include <span>

#include "common/common_types.h"
#include "common/settings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "video_core/renderer_vulkan/vk_viewport_scale.h"

namespace Vulkan::Nvn::Rescale {

struct Factor {
    u32 up{1};
    u32 shift{0};
    u32 denominator{1};
    bool preserve_guest_dimensions{};

    [[nodiscard]] constexpr u64 Divisor() const noexcept {
        return u64{denominator} << shift;
    }

    [[nodiscard]] constexpr bool Active() const noexcept {
        return up != Divisor();
    }
    [[nodiscard]] constexpr u32 Scale(u32 value) const noexcept {
        if (value == 0) {
            return 0;
        }
        u64 scaled = (u64{value} * up) >> shift;
        if (denominator != 1) {
            scaled /= denominator;
        }
        return static_cast<u32>(std::clamp(scaled, u64{1}, u64{std::numeric_limits<u32>::max()}));
    }
    [[nodiscard]] constexpr s32 ScaleStart(s32 value) const noexcept {
        return ClampOffset(ScaleEdge(value, false));
    }
    [[nodiscard]] constexpr s32 ScaleEnd(s32 value) const noexcept {
        return ClampOffset(ScaleEdge(value, true));
    }
    [[nodiscard]] constexpr s64 ScaleEdge(s64 value, bool ceil) const noexcept {
        const s64 numerator = value * up;
        if (denominator == 1) {
            const s64 mask = (s64{1} << shift) - 1;
            return (numerator >> shift) + (ceil && (numerator & mask) != 0);
        }
        const s64 divisor = static_cast<s64>(Divisor());
        const s64 whole = numerator / divisor;
        const s64 remainder = numerator % divisor;
        return ceil ? whole + (remainder > 0) : whole - (remainder < 0);
    }
    [[nodiscard]] static constexpr s32 ClampOffset(s64 value) noexcept {
        return static_cast<s32>(std::clamp(value, s64{std::numeric_limits<s32>::min()},
                                           s64{std::numeric_limits<s32>::max()}));
    }
    [[nodiscard]] constexpr float UpFactor() const noexcept {
        return static_cast<float>(up) / static_cast<float>(Divisor());
    }
    [[nodiscard]] constexpr float DownFactor() const noexcept {
        return static_cast<float>(Divisor()) / static_cast<float>(up);
    }
    [[nodiscard]] constexpr bool KeepsGuestSize(u32 size) const noexcept {
        return (u64{Scale(size)} * Divisor()) / up == size;
    }
    [[nodiscard]] constexpr bool operator==(const Factor&) const noexcept = default;
};

[[nodiscard]] inline Factor CurrentFactor() noexcept {
    const Settings::ResolutionScalingInfo& info = Settings::values.resolution_info;
    return {info.up_scale, info.down_shift, info.down_divisor, info.preserve_guest_dimensions};
}

enum class State : u8 {
    Native,
    Scaled,
    Both,
};

[[nodiscard]] constexpr bool NativeIsStale(State state) noexcept {
    return state == State::Scaled;
}
[[nodiscard]] constexpr bool TwinIsCurrent(State state) noexcept {
    return state != State::Native;
}
[[nodiscard]] constexpr State AfterNativeWrite() noexcept {
    return State::Native;
}
[[nodiscard]] constexpr State AfterScaledWrite() noexcept {
    return State::Scaled;
}
[[nodiscard]] constexpr State AfterBlit() noexcept {
    return State::Both;
}


inline constexpr u32 HEIGHT_THRESHOLD = 288;

struct Shape {
    bool two_d{false};
    bool linear{false};
    bool alias{false};
    bool sparse{false};
    bool transcoded{false};
    bool color{true};
    bool blit_ok{true};
    u32 levels{1};
    u32 samples{1};
    u32 width{0};
    u32 height{0};
    u32 max_dimension{16384};
};

enum class Reason : u8 {
    Eligible,
    Inactive,
    NotTwoD,
    Linear,
    Alias,
    Sparse,
    Transcoded,
    Levels,
    Multisampled,
    NoBlit,
    TooSmall,
    TooLarge,
    GuestSize,
};

[[nodiscard]] constexpr const char* ReasonName(Reason reason) noexcept {
    switch (reason) {
    case Reason::Eligible:
        return "eligible";
    case Reason::Inactive:
        return "resolution 1X";
    case Reason::NotTwoD:
        return "not a 2D / 2D array texture";
    case Reason::Linear:
        return "pitch-linear";
    case Reason::Alias:
        return "block-view alias";
    case Reason::Sparse:
        return "sparse";
    case Reason::Transcoded:
        return "decoded stand-in of a compressed format";
    case Reason::Levels:
        return "mip chain";
    case Reason::Multisampled:
        return "multisampled";
    case Reason::NoBlit:
        return "format cannot be blitted";
    case Reason::TooSmall:
        return "colour image not taller than 288 rows";
    case Reason::TooLarge:
        return "scaled size beyond the device limits";
    case Reason::GuestSize:
        return "scaled image dimensions would change the guest size query";
    }
    return "?";
}

[[nodiscard]] constexpr Reason Classify(const Factor& factor, const Shape& shape) noexcept {
    if (!factor.Active()) {
        return Reason::Inactive;
    }
    if (!shape.two_d) {
        return Reason::NotTwoD;
    }
    if (shape.linear) {
        return Reason::Linear;
    }
    if (shape.alias) {
        return Reason::Alias;
    }
    if (shape.sparse) {
        return Reason::Sparse;
    }
    if (shape.transcoded) {
        return Reason::Transcoded;
    }
    if (shape.levels != 1) {
        return Reason::Levels;
    }
    if (shape.samples != 1) {
        return Reason::Multisampled;
    }
    if (!shape.blit_ok) {
        return Reason::NoBlit;
    }
    if (shape.color && shape.height <= HEIGHT_THRESHOLD) {
        return Reason::TooSmall;
    }
    if (factor.Scale(shape.width) > shape.max_dimension ||
        factor.Scale(shape.height) > shape.max_dimension) {
        return Reason::TooLarge;
    }
    if (factor.preserve_guest_dimensions &&
        (!factor.KeepsGuestSize(shape.width) || !factor.KeepsGuestSize(shape.height))) {
        return Reason::GuestSize;
    }
    return Reason::Eligible;
}

class SceneSizes {
public:
    void Add(u32 width, u32 height) {
        sizes.insert(Key(width, height));
    }
    [[nodiscard]] bool Contains(u32 width, u32 height) const {
        return sizes.contains(Key(width, height));
    }
    [[nodiscard]] size_t Size() const noexcept {
        return sizes.size();
    }

private:
    static constexpr u64 Key(u32 width, u32 height) noexcept {
        return (u64{width} << 32) | height;
    }
    std::set<u64> sizes;
};

[[nodiscard]] inline bool PassScaled(const Factor& factor, std::span<const Shape> colors,
                                     const Shape* depth, const SceneSizes& scene) {
    if (!factor.Active() || (colors.empty() && depth == nullptr)) {
        return false;
    }
    for (const Shape& shape : colors) {
        if (Classify(factor, shape) != Reason::Eligible) {
            return false;
        }
    }
    if (depth != nullptr) {
        if (Classify(factor, *depth) != Reason::Eligible) {
            return false;
        }
        if (colors.empty() && !scene.Contains(depth->width, depth->height)) {
            return false;
        }
    }
    return true;
}


struct Rect {
    s32 x{};
    s32 y{};
    u32 width{};
    u32 height{};
    [[nodiscard]] constexpr bool operator==(const Rect&) const noexcept = default;
};

[[nodiscard]] constexpr Rect ScaleRect(const Factor& factor, const Rect& rect) noexcept {
    const s64 x0 = factor.ScaleEdge(rect.x, false);
    const s64 y0 = factor.ScaleEdge(rect.y, false);
    const s64 x1 = rect.width == 0 ? x0 : factor.ScaleEdge(s64{rect.x} + rect.width, true);
    const s64 y1 = rect.height == 0 ? y0 : factor.ScaleEdge(s64{rect.y} + rect.height, true);
    const auto extent = [](s64 length) {
        return static_cast<u32>(std::clamp(length, s64{0}, s64{std::numeric_limits<u32>::max()}));
    };
    return {Factor::ClampOffset(x0), Factor::ClampOffset(y0), extent(x1 - x0), extent(y1 - y0)};
}

[[nodiscard]] inline VkViewport ScaleViewport(const Factor& factor, VkViewport viewport) {
    const float scale = factor.UpFactor();
    const auto scale_coordinate = [&](float value) {
        if (factor.denominator == 1) {
            return ScaleViewportValue(value, scale);
        }
        const double transformed = static_cast<double>(value) * factor.up /
                                   static_cast<double>(factor.Divisor());
        return static_cast<float>(scale < 1.0f ? std::round(transformed) : transformed);
    };
    viewport.x = scale_coordinate(viewport.x);
    viewport.y = scale_coordinate(viewport.y);
    if (viewport.width > 0.0f) {
        viewport.width = (std::max)(scale_coordinate(viewport.width), 1.0f);
    }
    viewport.height = scale_coordinate(viewport.height);
    return viewport;
}

struct CopyRegion {
    s32 src_x{};
    s32 src_y{};
    s32 dst_x{};
    s32 dst_y{};
    u32 width{};
    u32 height{};
    [[nodiscard]] constexpr bool operator==(const CopyRegion&) const noexcept = default;
};

[[nodiscard]] constexpr CopyRegion ScaleCopy(const Factor& factor, const CopyRegion& region,
                                             u32 src_scaled_width, u32 src_scaled_height,
                                             u32 dst_scaled_width,
                                             u32 dst_scaled_height) noexcept {
    CopyRegion out{
        .src_x = factor.ScaleStart(region.src_x),
        .src_y = factor.ScaleStart(region.src_y),
        .dst_x = factor.ScaleStart(region.dst_x),
        .dst_y = factor.ScaleStart(region.dst_y),
        .width = factor.Scale(region.width),
        .height = factor.Scale(region.height),
    };
    const auto room = [](u32 size, s32 at) {
        return at < 0 ? 0u : (size > static_cast<u32>(at) ? size - static_cast<u32>(at) : 0u);
    };
    out.width = (std::min)({out.width, room(src_scaled_width, out.src_x),
                            room(dst_scaled_width, out.dst_x)});
    out.height = (std::min)({out.height, room(src_scaled_height, out.src_y),
                             room(dst_scaled_height, out.dst_y)});
    return out;
}


inline constexpr u32 PUSH_WORDS = Shader::Backend::SPIRV::NUM_TEXTURE_AND_IMAGE_SCALING_WORDS;
inline constexpr u32 TEXTURE_BITS = Shader::Backend::SPIRV::NUM_TEXTURE_SCALING_WORDS * 32;
inline constexpr u32 IMAGE_BITS = Shader::Backend::SPIRV::NUM_IMAGE_SCALING_WORDS * 32;

class Words {
public:
    using Data = std::array<u32, PUSH_WORDS>;

    void SetTexture(u32 index) noexcept {
        if (index < TEXTURE_BITS) {
            words[index / 32] |= 1u << (index % 32);
        }
    }
    void SetImage(u32 index) noexcept {
        if (index < IMAGE_BITS) {
            words[Shader::Backend::SPIRV::NUM_TEXTURE_SCALING_WORDS + index / 32] |=
                1u << (index % 32);
        }
    }
    [[nodiscard]] bool TextureIsSet(u32 index) const noexcept {
        return index < TEXTURE_BITS && ((words[index / 32] >> (index % 32)) & 1u) != 0;
    }
    [[nodiscard]] bool ImageIsSet(u32 index) const noexcept {
        return index < IMAGE_BITS &&
               ((words[Shader::Backend::SPIRV::NUM_TEXTURE_SCALING_WORDS + index / 32] >>
                 (index % 32)) &
                1u) != 0;
    }
    [[nodiscard]] bool Any() const noexcept {
        for (const u32 word : words) {
            if (word != 0) {
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] const Data& Get() const noexcept {
        return words;
    }
    void Clear() noexcept {
        words = {};
    }

private:
    Data words{};
};

}
