// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <cstdlib>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <string>
#include <system_error>

#include <catch2/catch_session.hpp>

#include "common/fs/path_util.h"
#include "tests/temp_path.h"

namespace {

class TestShaderCache {
public:
    bool Create() {
        std::error_code error;
        const auto temp = std::filesystem::temp_directory_path(error);
        if (error) return false;
        const auto parent = std::filesystem::canonical(temp, error);
        if (error) return false;
        for (size_t attempt = 0; attempt < 128; ++attempt) {
            const auto candidate = Tests::UniqueTempPath("eglantine-tests-shader");
            error.clear();
            if (!std::filesystem::create_directory(candidate, error)) {
                if (error && error != std::errc::file_exists) return false;
                continue;
            }
            const auto resolved = std::filesystem::canonical(candidate, error);
            if (error || resolved.parent_path() != parent ||
                std::filesystem::is_symlink(std::filesystem::symlink_status(candidate, error)) || error) {
                return false;
            }
            path = candidate;
            owned = resolved;
            std::random_device random;
            token = std::to_string(random()) + "-" + std::to_string(random());
            marker = path / (".test-owner-" + token);
            {
                std::ofstream file(marker, std::ios::binary | std::ios::out | std::ios::trunc);
                file << token;
                file.flush();
                if (!file.good()) return false;
            }
            Common::FS::SetEdenPath(Common::FS::EdenPath::ShaderDir, path);
            if (Common::FS::GetEdenPath(Common::FS::EdenPath::ShaderDir) != path) return false;
#ifdef _WIN32
            if (_putenv_s("EDEN_NX2_NVN_CACHE_DIR", "") != 0) return false;
#else
            if (unsetenv("EDEN_NX2_NVN_CACHE_DIR") != 0) return false;
#endif
            return true;
        }
        return false;
    }

    ~TestShaderCache() {
        if (path.empty()) return;
        std::error_code error;
        const auto resolved = std::filesystem::canonical(path, error);
        if (error || resolved != owned ||
            std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) || error) {
            return;
        }
        const auto marker_status = std::filesystem::symlink_status(marker, error);
        if (error || !std::filesystem::is_regular_file(marker_status)) return;
        std::ifstream file(marker, std::ios::binary);
        if (!file.is_open()) return;
        std::string contents(token.size(), '\0');
        file.read(contents.data(), static_cast<std::streamsize>(contents.size()));
        if (file.gcount() != static_cast<std::streamsize>(contents.size()) ||
            contents != token || file.peek() != std::char_traits<char>::eof()) return;
        file.close();
        std::filesystem::remove_all(path, error);
    }

private:
    std::filesystem::path path;
    std::filesystem::path owned;
    std::filesystem::path marker;
    std::string token;
};

} // namespace

int main(int argc, char* argv[]) {
    try {
        TestShaderCache cache;
        if (!cache.Create()) {
            std::cerr << "Cannot create isolated test shader cache\n";
            return 1;
        }
        return Catch::Session().run(argc, argv);
    } catch (const std::exception& e) {
        std::cerr << "Cannot initialize isolated test shader cache: " << e.what() << '\n';
        return 1;
    }
}
