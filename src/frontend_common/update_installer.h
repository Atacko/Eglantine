// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Lichii Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace UpdateInstaller {

class Lock {
public:
    explicit Lock(const std::filesystem::path& path);
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

    bool Held() const;

private:
    std::intptr_t handle;
};

std::filesystem::path LockPath(const std::filesystem::path& target);

std::filesystem::path StagedPath(const std::filesystem::path& target);

std::filesystem::path PreviousPath(const std::filesystem::path& target);

bool CanReplace(const std::filesystem::path& target);

bool Swap(const std::filesystem::path& staged, const std::filesystem::path& target,
          std::error_code& ec);

bool Rollback(const std::filesystem::path& target, std::error_code& ec);

inline constexpr std::string_view ManifestName = "install-manifest.txt";

inline constexpr std::string_view BackupName = ".update-backup";

inline constexpr std::string_view PendingBackupName = ".update-backup.tmp";

bool HasPendingBackup(const std::filesystem::path& install_dir);

bool Install(const std::filesystem::path& staging, const std::filesystem::path& install_dir,
             std::error_code& ec);

std::string StripPathListEntries(std::string_view list, std::string_view dir);

}
