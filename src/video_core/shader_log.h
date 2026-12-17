// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <filesystem>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace VideoCommon::ShaderLog {

enum class Path { Emulated, Hle };

enum class Outcome { Translated, DiskCache, Rejected, Fallback };

namespace detail {
extern std::atomic<bool> g_enabled;
}

[[nodiscard]] inline bool Enabled() noexcept {
    return detail::g_enabled.load(std::memory_order_relaxed);
}

void Start();

void SetTitle(u64 title_id, std::string_view build_id);

[[nodiscard]] bool TitleKnown() noexcept;

void Stop();

void NoteFrame() noexcept;
[[nodiscard]] u64 Frame() noexcept;


[[nodiscard]] bool ClaimProgram(u64 hash);

struct Program {
    u64 hash{};
    std::string_view stage;
    u64 guest_address{};
    std::span<const u8> bytes;
    std::span<const u8> control;
    bool maxwell{};
    bool rejected{};
    std::string_view reason;
    u32 failed_instruction{~0U};
};
void SubmitProgram(const Program& program);


[[nodiscard]] bool ClaimPipeline(u64 pipeline_key);

void NoteAsyncSkip(u64 pipeline_key);

struct File {
    std::string name;
    std::vector<u8> data;
};

struct Stage {
    std::string_view stage;
    u64 hash{};
};

struct Pipeline {
    Path path{};
    u64 key{};
    std::vector<Stage> stages;
    Outcome outcome{Outcome::Translated};
    std::string reason;
    double compile_ms{};
    std::string state_json;
    std::vector<File> files;
};
void SubmitPipeline(Pipeline&& pipeline);

[[nodiscard]] std::filesystem::path SessionDirectory();

[[nodiscard]] std::string Quote(std::string_view text);

}
