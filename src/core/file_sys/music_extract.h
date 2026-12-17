// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <atomic>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace FileSys::Music {

enum class Layout {
    ByKind,
    Flat,
};

enum class Encoding {
    Wav,
    Opus,
};

enum class Kind : u32 {
    Bgm,
    Cutscene,
    Title,
    Segments,
    Stems,
    Count,
};
constexpr std::size_t KindCount = static_cast<std::size_t>(Kind::Count);

std::string_view KindName(Kind kind);

struct Options {
    std::filesystem::path out_dir;
    Layout layout{Layout::ByKind};
    Encoding encoding{Encoding::Wav};
    std::array<bool, KindCount> kinds{true, true, true, true, true};
    std::vector<u8> cover_override;
};

struct Progress {
    u64 files_done{};
    u64 files_total{};
    u64 bytes_done{};
    u64 bytes_total{};
    std::string current;
};

enum class Result { Success, Cancelled, InvalidSource, NoMusic, IoError };

struct Summary {
    u64 files_ok{};
    u64 files_failed{};
    u64 duplicates{};
};

struct SourceInfo {
    std::string game_title;
    u64 stream_count{};
    u64 stream_bytes{};
    std::array<u64, KindCount> kind_counts{};
    std::vector<u8> cover;
};

bool ScanMusic(const std::string& game_path, SourceInfo& info);

Result ExtractMusic(const std::string& game_path, const Options& options,
                    const std::function<void(const Progress&)>& progress = {},
                    const std::atomic_bool* cancel = nullptr, Summary* summary_out = nullptr,
                    std::string* error_out = nullptr);

}
