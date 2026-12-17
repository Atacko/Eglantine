// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::PathDiff {

enum class Path : u8 { Emulated, Hle };
[[nodiscard]] std::string_view PathName(Path path) noexcept;

struct Spec {
    std::vector<u64> hashes;
    u64 present{};
    u32 count{8};
    u32 chase_bytes{4096};
    u32 max_pointers{64};
    u64 max_range{u64{16} << 20};
};

[[nodiscard]] std::optional<Spec> ParseSpec(std::string_view text, std::string& error);

namespace detail {
extern std::atomic<bool> g_enabled;
}

[[nodiscard]] inline bool Enabled() noexcept {
    return detail::g_enabled.load(std::memory_order_relaxed);
}
[[nodiscard]] const Spec& Config();
void SetConfigForTest(std::optional<Spec> spec);

[[nodiscard]] u64 CodeKey(std::span<const u8> code, u32 header_bytes);

void NoteCodeKey(u64 stage_hash, u64 code_key);
[[nodiscard]] u64 CodeKeyOf(u64 stage_hash);

class Selector {
public:
    [[nodiscard]] std::optional<u32> Claim(u64 present, u64 stage_hash, u64 code_key);
    [[nodiscard]] bool Done() const noexcept;

private:
    u64 current_present{};
    std::unordered_map<u64, u32> ordinals;
    u32 taken{};
};

struct Range {
    std::string role;
    u32 index{};
    std::string source;
    u64 address{};
    u64 bound_size{};
    bool written{};
    std::string view{"gpu"};
    std::vector<u8> before;
    std::vector<u8> after;
    bool has_after{};
};

struct Sampler {
    u32 mag_filter{};
    u32 min_filter{};
    u32 mipmap_mode{};
    std::array<u32, 3> address{};
    float lod_bias{};
    float min_lod{};
    float max_lod{};
    bool anisotropy{};
    float max_anisotropy{};
    bool compare{};
    u32 compare_op{};
    u32 border_color{};
    std::array<float, 4> border{};
    u32 reduction{};
};

struct Texture {
    std::string source;
    u32 index{};
    bool image{};
    bool resolved{};
    u32 handle{};
    u32 width{};
    u32 height{};
    u32 depth{};
    u32 levels{};
    u32 layers{};
    u32 format{};
    u32 view_type{};
    u32 base_level{};
    u32 view_levels{};
    u32 base_layer{};
    u32 view_layers{};
    std::array<u32, 4> swizzle{};
    std::optional<Sampler> sampler;
};

struct PathSpecific {
    u32 cbuf{};
    u32 offset{};
    u32 size{};
    std::string why;
};

struct Draw {
    bool indexed{};
    bool indirect{};
    u32 count{};
    u32 instances{};
    u32 first{};
    s32 base_vertex{};
    u32 base_instance{};
    u32 topology{};
};

struct Capture {
    Path path{};
    u64 present{};
    u32 ordinal{};
    std::string kind{"dispatch"};
    std::string stage{"cs"};
    u64 hash{};
    u64 code_key{};
    std::array<u32, 3> groups{};
    bool indirect{};
    std::array<u32, 3> block{};
    std::optional<Draw> draw;
    bool raw_global{};
    std::vector<Range> ranges;
    std::vector<Texture> textures;
    std::vector<PathSpecific> path_specific;
    std::vector<std::string> notes;
};

struct Pointer {
    u32 offset{};
    u64 value{};
};
[[nodiscard]] std::vector<Pointer> FindPointers(std::span<const u8> bytes,
                                                const std::function<bool(u64)>& resolves,
                                                u32 limit);

[[nodiscard]] std::string Source(u32 cbuf);
[[nodiscard]] std::string Source(u32 cbuf, u32 offset);

[[nodiscard]] std::string ToJson(const Capture& capture, std::string_view blob_name);
[[nodiscard]] std::vector<u8> Blob(const Capture& capture);

std::filesystem::path Write(const Capture& capture);

[[nodiscard]] std::filesystem::path Directory(Path path);

}
