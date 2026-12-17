// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "common/common_types.h"

namespace FileSys::Nup {

struct PackProgress {
    u64 bytes_done{};
    u64 bytes_total{};
    u64 files_done{};
    u64 files_total{};
};

enum class PackResult { Success, Cancelled, InvalidSource, IoError };

constexpr u64 DefaultRawThreshold = 256ULL * 1024 * 1024;

struct Metadata {
    std::string title_name;
    std::vector<u8> icon;
    std::string display_version;
    std::string publisher;
    std::vector<std::pair<std::string, std::string>> localized_titles;
    std::string version_source;
};

struct PackOptions {
    bool delete_sources = false;
    u64 chunk_bytes = 256ULL * 1024 * 1024;
    int zstd_level = 3;
    u64 raw_threshold = DefaultRawThreshold;
    Metadata metadata;
};

bool IsLooseDump(const std::filesystem::path& dir);
std::optional<std::filesystem::path> DumpRootFromMain(const std::filesystem::path& main);
Metadata ProbeMetadata(const std::filesystem::path& dump_root);
std::filesystem::path DefaultArchivePath(const std::filesystem::path& dump_root);

PackResult PackDump(const std::filesystem::path& dump_root, const std::filesystem::path& archive,
                    const PackOptions& options = {},
                    const std::function<void(const PackProgress&)>& progress = {},
                    const std::atomic_bool* cancel = nullptr, std::string* error_out = nullptr);

bool HasResumableJournal(const std::filesystem::path& archive);

enum class ExtractResult { Success, Cancelled, InvalidSource, IoError };

ExtractResult ExtractNup(const std::filesystem::path& archive,
                         const std::filesystem::path& out_dir,
                         const std::function<void(const PackProgress&)>& progress = {},
                         const std::atomic_bool* cancel = nullptr,
                         std::string* error_out = nullptr);
std::filesystem::path DefaultExtractPath(const std::filesystem::path& archive);

struct MetadataEdit {
    std::optional<std::string> title_name;
    std::optional<std::vector<u8>> icon;
    std::optional<std::string> display_version;
    std::optional<std::string> publisher;
    std::optional<std::vector<std::pair<std::string, std::string>>> localized_titles;
};

enum class EditResult { Success, Cancelled, InvalidSource, IoError, NoChange };

EditResult EditNupMetadata(const std::filesystem::path& archive, const MetadataEdit& edit,
                           std::string* error_out = nullptr,
                           const std::atomic_bool* cancel = nullptr,
                           const std::function<void(const PackProgress&)>& progress = {});
Metadata ProbeNupMetadata(const std::filesystem::path& archive);

}
