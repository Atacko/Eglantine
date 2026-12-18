// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/common_funcs.h"
#include "common/common_types.h"
#include "core/savestate/service_inventory.h"

using Core::SaveState::ServiceInventory::EncodedCmifArgumentBytes;
using Core::SaveState::ServiceInventory::EncodedCmifArgumentU64;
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

TEST_CASE("SVCI replay refuses layouts that run past the command buffer", "[savestate]") {
    auto c_past_end = CmifRequest(0);
    c_past_end[1] = 0x000003ff | (2u << 10);
    REQUIRE_FALSE(EncodedCommandMatches(c_past_end, 0, false, false));

    auto c_inside = CmifRequest(0);
    c_inside[1] = 0x00000008 | (2u << 10);
    REQUIRE(EncodedCommandMatches(c_inside, 0, false, false));

    const std::vector<u32> descriptors_past_end{0xfff00004, 0x00000008};
    REQUIRE_FALSE(EncodedCommandMatches(descriptors_past_end, 0, false, false));

    std::vector<u32> tipc_c_past_end{16 + 3, 0x000003ff | (2u << 10)};
    REQUIRE_FALSE(EncodedCommandMatches(tipc_c_past_end, 3, true, false));
}

TEST_CASE("SVCI replay reads CMIF arguments after the command", "[savestate]") {
    const std::vector<u32> plain{0x00000004, 0x00000010, 0, 0, Sfci, 0, 51, 0,
                                 1,          0,          0x89abcdef, 0x01234567};
    REQUIRE(EncodedCmifArgumentU64(plain, false, 8) == 0x0123456789abcdefULL);
    REQUIRE(EncodedCmifArgumentU64(plain, false, 0) == 1);
    REQUIRE_FALSE(EncodedCmifArgumentU64(plain, false, 2).has_value());
    REQUIRE_FALSE(EncodedCmifArgumentU64(plain, false, 220).has_value());

    const std::vector<u32> domain{0x00000004, 0x00000014, 0, 0, 1, 7, 0, 0, Sfci, 0, 51, 0,
                                  1,          0,          0x89abcdef, 0x01234567};
    REQUIRE(EncodedCmifArgumentU64(domain, true, 8) == 0x0123456789abcdefULL);
    REQUIRE_FALSE(EncodedCmifArgumentU64(std::vector<u32>{16 + 3, 0}, false, 0).has_value());
}

TEST_CASE("SVCI replay reads whole CMIF arguments only inside the command buffer", "[savestate]") {
    const std::vector<u32> plain{0x00000004, 0x00000010, 0, 0, Sfci,       0,
                                 51,         0,          1, 0, 0x89abcdef, 0x01234567};
    const auto attribute = EncodedCmifArgumentBytes(plain, false, 0, 0x48);
    REQUIRE(attribute.has_value());
    REQUIRE(attribute->size() == 0x48);
    REQUIRE((*attribute)[0] == 1);
    REQUIRE((*attribute)[8] == 0xef);
    REQUIRE((*attribute)[0x47] == 0);
    REQUIRE(EncodedCmifArgumentBytes(plain, false, 0, 56 * 4).has_value());
    REQUIRE_FALSE(EncodedCmifArgumentBytes(plain, false, 0, 56 * 4 + 1).has_value());
    REQUIRE_FALSE(EncodedCmifArgumentBytes(plain, false, 224, 1).has_value());
    REQUIRE_FALSE(EncodedCmifArgumentBytes(plain, false, 2, 8).has_value());
    REQUIRE_FALSE(EncodedCmifArgumentBytes(std::vector<u32>{16 + 3, 0}, false, 0, 1).has_value());
}
