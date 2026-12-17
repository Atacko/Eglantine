// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <string_view>

namespace Tests {

[[nodiscard]] std::filesystem::path UniqueTempPath(std::string_view stem,
                                                   std::string_view extension = {});

class TempDir {
public:
    explicit TempDir(std::string_view stem);
    ~TempDir();

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;

    [[nodiscard]] const std::filesystem::path& Path() const {
        return path;
    }

private:
    std::filesystem::path path;
};

}
