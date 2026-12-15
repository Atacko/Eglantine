// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string_view>

#include "video_core/renderer_vulkan/nvn/nvn_pipeline_disk.h"

namespace Vulkan::Nvn::Discovery {

using BuildId = std::array<u8, 32>;
enum class Source : u32 { Observed, ArchiveCandidate };

struct DefaultPolicy {
    bool read;
    bool record;
};

[[nodiscard]] inline DefaultPolicy PolicyForEnvironment(bool has_identity, const char* value) {
    if (!has_identity) {
        return {};
    }
    if (!value) {
        return {true, true};
    }
    const std::string_view mode{value};
    return {mode == "1" || mode == "read", mode == "1"};
}

inline constexpr size_t MAX_FILE_BYTES = 64 * 1024 * 1024;
inline constexpr size_t MAX_RECORDS = 4096;
inline constexpr size_t MAX_RECORD_BYTES = 2 * 1024 * 1024;
inline constexpr size_t MAX_CONTROL_BYTES = 64 * 1024;
inline constexpr size_t MAX_CODE_BYTES = 512 * 1024;
inline constexpr size_t MAX_QUERIES = 4096;

struct Program {
    u64 hash{};
    std::vector<u8> control;
    std::vector<u8> code;
};

/// One observed program tuple and pass, or one observed dispatch.
struct Inputs {
    std::array<Program, STAGE_COUNT> programs;
    GraphicsFixedState state{};
    GuestRenderPassKey targets;
    std::vector<TextureQuery> queries;
    std::optional<u32> compute_local_memory_size;
    std::optional<u32> compute_shared_memory_size;
};

struct ReadSnapshot {
    /// A previously observed record boundary to reopen, or zero to read the current prefix.
    size_t limit{};
    u64 fingerprint{};
};

[[nodiscard]] bool HasIdentity(u64 title, const BuildId& build);
[[nodiscard]] std::string FileName(u64 title, const BuildId& build);
[[nodiscard]] std::vector<u8> Encode(const Inputs& inputs);
[[nodiscard]] Disk::LoadResult Load(const std::filesystem::path& path, u64 title,
                                    const BuildId& build, std::vector<Inputs>& out,
                                    Source source = Source::Observed,
                                    ReadSnapshot* snapshot = nullptr,
                                    std::vector<u8>* checkpoint = nullptr,
                                    bool validate_framing_only = false);
[[nodiscard]] bool Save(const std::filesystem::path& path, u64 title, const BuildId& build,
                        std::span<const Inputs> inputs, Source source = Source::Observed,
                        std::span<const u8> checkpoint = {}, std::stop_token stop = {});
[[nodiscard]] bool SaveFramed(const std::filesystem::path& path, u64 title, const BuildId& build,
                              std::span<const std::vector<u8>> frames);

} // namespace Vulkan::Nvn::Discovery
