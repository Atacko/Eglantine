// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace FrontendCommon::NxArchive {

std::string WithNxExtension(std::string path);

std::vector<std::filesystem::path> RegularFiles(const std::filesystem::path& directory);

bool IsTitleEdit(std::string_view edited, std::string_view shown);

std::filesystem::path UpdateFolder(const std::filesystem::path& chosen);

std::string TreeImportManifest(const std::filesystem::path& dump_root, std::string& error);

}
