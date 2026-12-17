// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/savestate/archive.h"

using namespace Common::SaveState;

namespace {

constexpr u32 TagA = MakeTag("TSTA");
constexpr u32 TagB = MakeTag("TSTB");

struct Pod {
    u32 a;
    u64 b;
    float c;
};

void WriteSample(Archive& ar) {
    {
        SectionScope s{ar, TagA, 1, 2};
        u32 value = 0x12345678;
        std::string text = "hello";
        std::vector<u16> list{1, 2, 3};
        Pod pod{7, 0x1122334455667788ULL, 1.5f};
        ar.Do(value);
        ar.Do(text);
        ar.Do(list);
        ar.Do(pod);
    }
    {
        SectionScope s{ar, TagB, 1, 1};
        const std::vector<u8> blob(1000, 0xAB);
        u32 size = static_cast<u32>(blob.size());
        ar.Do(size);
        ar.WriteSpan(blob);
    }
}

} // namespace

TEST_CASE("SaveState archive round trip", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    WriteSample(out);
    REQUIRE(out.Ok());
    const std::vector<u8> body = out.TakeBuffer();

    Archive in = Archive::ForRead(body);
    REQUIRE(in.PeekSectionTag() == TagA);
    {
        SectionScope s{in, TagA, 1, 2};
        REQUIRE(s.Version() == 2);
        u32 value = 0;
        std::string text;
        std::vector<u16> list;
        Pod pod{};
        in.Do(value);
        in.Do(text);
        in.Do(list);
        in.Do(pod);
        REQUIRE(value == 0x12345678);
        REQUIRE(text == "hello");
        REQUIRE(list == std::vector<u16>{1, 2, 3});
        REQUIRE(pod.a == 7);
        REQUIRE(pod.b == 0x1122334455667788ULL);
        REQUIRE(pod.c == 1.5f);
    }
    {
        SectionScope s{in, TagB, 1, 1};
        REQUIRE(s);
        u32 size = 0;
        in.Do(size);
        const auto blob = in.ReadSpan(size);
        REQUIRE(blob.size() == 1000);
        REQUIRE(blob[999] == 0xAB);
    }
    REQUIRE(in.Ok());
    REQUIRE(in.Remaining() == 0);
    REQUIRE(!in.PeekSectionTag().has_value());
}

TEST_CASE("SaveState archive section handling", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    WriteSample(out);
    const std::vector<u8> body = out.TakeBuffer();

    SECTION("a reader may skip fields a newer writer appended") {
        Archive in = Archive::ForRead(body);
        {
            SectionScope s{in, TagA, 1, 2};
            u32 value = 0;
            in.Do(value);
        }
        SectionScope s{in, TagB, 1, 1};
        REQUIRE(s);
        REQUIRE(in.Ok());
    }

    SECTION("whole sections can be skipped") {
        Archive in = Archive::ForRead(body);
        in.SkipSection();
        REQUIRE(in.PeekSectionTag() == TagB);
    }

    SECTION("a newer section version than supported is refused") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagA, 1, 1};
        REQUIRE(!s);
        REQUIRE(!in.Ok());
    }

    SECTION("a wrong tag is refused and later reads do nothing") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagB, 1, 1};
        REQUIRE(!s);
        u32 value = 99;
        in.Do(value);
        REQUIRE(value == 99);
        REQUIRE(!in.Ok());
    }

    SECTION("truncated data fails instead of overrunning") {
        const std::vector<u8> truncated(body.begin(), body.begin() + body.size() / 2);
        Archive in = Archive::ForRead(truncated);
        {
            SectionScope s{in, TagA, 1, 2};
        }
        SectionScope s{in, TagB, 1, 1};
        REQUIRE(!in.Ok());
    }
}

TEST_CASE("SaveState file container", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    WriteSample(out);
    const std::vector<u8> body = out.TakeBuffer();

    FileHeader header{};
    header.program_id = 0x0100000000010000ULL;
    CopyString(header.build_revision, "abc123");

    for (const bool compress : {false, true}) {
        const std::vector<u8> file = PackFile(header, body, compress);
        FileHeader read_header{};
        std::vector<u8> read_body;
        REQUIRE(UnpackFile(file, "abc123", read_header, read_body) == FileCheck::Ok);
        REQUIRE(read_header.program_id == header.program_id);
        REQUIRE(ViewString(read_header.build_revision) == "abc123");
        REQUIRE(read_body == body);

        REQUIRE(UnpackFile(file, "other", read_header, read_body) == FileCheck::BuildMismatch);
        REQUIRE(UnpackFile(file, "", read_header, read_body) == FileCheck::Ok);

        std::vector<u8> bad = file;
        bad[0] = 'X';
        REQUIRE(UnpackFile(bad, "", read_header, read_body) == FileCheck::BadMagic);

        const std::vector<u8> short_file(file.begin(), file.begin() + 16);
        REQUIRE(UnpackFile(short_file, "", read_header, read_body) == FileCheck::TooShort);
    }
}
