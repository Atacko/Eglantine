// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>

#include "common/common_types.h"

namespace Core {
class System;
}

namespace VideoCommon::ShaderWarm {

std::filesystem::path ComputeWarmPath(u64 title_id);

std::filesystem::path WarmMarkerPath(const std::filesystem::path& warm_file);

std::filesystem::path WarmCountPath(const std::filesystem::path& warm_file);

u64 ReadWarmCount(const std::filesystem::path& warm_file);

struct WarmStamp {
    u64 size{};
    s64 write_time{};
    u64 entries{};
    u32 driver{};
    u32 device_id{};
    u32 cache_version{};

    [[nodiscard]] bool Matches(const WarmStamp& other) const noexcept {
        return size == other.size && write_time == other.write_time && driver == other.driver &&
               device_id == other.device_id && cache_version == other.cache_version;
    }
};

std::optional<WarmStamp> CurrentWarmStamp(const std::filesystem::path& warm_file, u64 entries,
                                          u32 driver, u32 device_id, u32 cache_version);

std::optional<WarmStamp> ReadWarmMarker(const std::filesystem::path& warm_file);

bool WriteWarmMarker(const std::filesystem::path& warm_file, const WarmStamp& stamp);

bool HasWarmFile(u64 title_id);

bool DeleteWarmFiles(u64 title_id, std::string* error = nullptr);

struct Progress {
    std::string stage;
    size_t done{};
    size_t total{};
    double fraction{};
    size_t programs{};
};

struct Result {
    bool ok{};
    std::string error;
    size_t archives{};
    size_t compute_programs{};
    size_t skipped{};
};

std::optional<std::string> WarmFilesStale(const std::filesystem::path& warm_file);

bool RefreshWarmFiles(Core::System& system, u64 title_id, std::stop_token stop);

Result BuildWarmFiles(Core::System& system, const std::filesystem::path& game_path, u64 title_id,
                      const std::function<void(const Progress&)>& progress,
                      std::stop_token stop);

struct BuildOptions {
    std::filesystem::path output_dir;
    size_t threads{};
};

Result BuildWarmFilesWith(Core::System& system, const std::filesystem::path& game_path,
                          u64 title_id, const BuildOptions& options,
                          const std::function<void(const Progress&)>& progress,
                          std::stop_token stop);

}
