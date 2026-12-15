// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdlib>
#include <filesystem>

#include <catch2/catch_test_macros.hpp>

#include "common/fs/path_util.h"

TEST_CASE("The test process isolates its default shader cache", "[test-cache-isolation]") {
    const auto shader = Common::FS::GetEdenPath(Common::FS::EdenPath::ShaderDir);
    REQUIRE(std::filesystem::is_directory(shader));
    CHECK(std::filesystem::canonical(shader).parent_path() ==
          std::filesystem::canonical(std::filesystem::temp_directory_path()));
    CHECK(shader.filename().string().starts_with("eglantine-tests-shader-"));
    CHECK(std::getenv("EDEN_NX2_NVN_CACHE_DIR") == nullptr);
}
