// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "symlink.h"

#ifdef _WIN32
#include <fmt/format.h>
#include <windows.h>
#endif

#include <boost/filesystem.hpp>

namespace fs = std::filesystem;

namespace Common::FS {

bool CreateSymlink(fs::path from, fs::path to)
{
    from.make_preferred();
    to.make_preferred();

    std::error_code ec;
    fs::create_directory_symlink(from, to, ec);
#ifdef _WIN32
    if (ec) {
        const std::string command = fmt::format("mklink /J \"{}\" \"{}\"",
                                                to.string(),
                                                from.string());
        return system(command.c_str()) == 0;
    }
#endif

    return !ec;
}

bool IsSymlink(const fs::path &path)
{
    return boost::filesystem::is_symlink(boost::filesystem::path{path});
}

}
