// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/file_sys/vfs/vfs_vector.h"

TEST_CASE("VectorVfsFile reads and writes nothing for empty files and empty ranges", "[vfs]") {
    FileSys::VectorVfsFile empty{};
    std::array<u8, 4> out{1, 2, 3, 4};
    // Empty vector: data() is null, so these used to call memcpy with a null source (UBSan).
    CHECK(empty.Read(out.data(), out.size(), 0) == 0);
    CHECK(empty.Read(out.data(), 0, 0) == 0);
    CHECK(empty.Write(nullptr, 0, 0) == 0);
    CHECK(empty.GetSize() == 0);
    CHECK(out == std::array<u8, 4>{1, 2, 3, 4});

    FileSys::VectorVfsFile file{std::vector<u8>{10, 20, 30}};
    // An offset past the end used to underflow the remaining size.
    CHECK(file.Read(out.data(), out.size(), 5) == 0);
    CHECK(file.Read(out.data(), out.size(), 3) == 0);
    CHECK(file.Read(out.data(), 2, 1) == 2);
    CHECK(out[0] == 20);
    CHECK(out[1] == 30);
    const std::array<u8, 2> in{7, 8};
    CHECK(file.Write(in.data(), in.size(), 4) == 2);
    CHECK(file.GetSize() == 6);
}
