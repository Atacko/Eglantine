// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/common_funcs.h"
#include "common/common_types.h"
#include "core/savestate/service_inventory.h"

using Core::SaveState::ServiceInventory::EncodedCommandMatches;

namespace {

constexpr u32 Sfci = Common::MakeMagic('S', 'F', 'C', 'I');

std::vector<u32> CmifRequest(u32 command) {
    return {0x00000004, 0x00000008, 0, 0, Sfci, 0, command, 0, 0, 0};
}

std::vector<u32> DomainRequest(u32 domain_command, u32 command) {
    return {0x00000004, 0x0000000c, 0, 0, domain_command, 7, 0, 0, Sfci, 0, command, 0};
}

}

TEST_CASE("SVCI replay checks the command a CMIF buffer encodes", "[savestate]") {
    const auto buffer = CmifRequest(0);
    REQUIRE(EncodedCommandMatches(buffer, 0, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(CmifRequest(1), 0, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(buffer, 0, true, false));
    REQUIRE_FALSE(EncodedCommandMatches(buffer, 0, false, true));
}

TEST_CASE("SVCI replay skips handle and buffer descriptors before the payload", "[savestate]") {
    const std::vector<u32> buffer{0x00010004, 0x80000008, 0x00000005, 1, 2, 0x11, 0x22, 0x1234,
                                  0,          0,          0,          0, Sfci, 0, 8, 0};
    REQUIRE(EncodedCommandMatches(buffer, 8, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(buffer, 0, false, false));
}

TEST_CASE("SVCI replay checks the command a TIPC buffer encodes", "[savestate]") {
    const std::vector<u32> buffer{16 + 3, 0};
    REQUIRE(EncodedCommandMatches(buffer, 3, true, false));
    REQUIRE_FALSE(EncodedCommandMatches(buffer, 4, true, false));
    REQUIRE_FALSE(EncodedCommandMatches(buffer, 3, false, false));
}

TEST_CASE("SVCI replay accepts only domain SendMessage requests", "[savestate]") {
    REQUIRE(EncodedCommandMatches(DomainRequest(1, 4), 4, false, true));
    REQUIRE_FALSE(EncodedCommandMatches(DomainRequest(1, 1), 4, false, true));
    REQUIRE_FALSE(EncodedCommandMatches(DomainRequest(2, 4), 4, false, true));
}

TEST_CASE("SVCI replay refuses control, close and malformed buffers", "[savestate]") {
    REQUIRE_FALSE(EncodedCommandMatches(std::vector<u32>{0x00000005, 0x00000008, 0, 0, Sfci, 0, 0},
                                        0, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(std::vector<u32>{0x00000002, 0}, 0, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(std::vector<u32>{0x00000004, 0x00000008, 0, 0, 0, 0, 0},
                                        0, false, false));
    REQUIRE_FALSE(EncodedCommandMatches(std::vector<u32>{}, 0, false, false));
}
