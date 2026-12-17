// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "common/savestate/archive.h"

using namespace Common::SaveState;

namespace {

constexpr u32 TagA = MakeTag("TSTA");
constexpr u32 TagB = MakeTag("TSTB");
constexpr u32 TagNested = MakeTag("TSTN");
constexpr u32 TagUnknown = MakeTag("ZZZZ");

constexpr size_t SectionHeaderBytes = 16; // tag u32, version u32, size u64

struct Pod {
    u32 a;
    u64 b;
    float c;
};

enum class Colour : u16 { Red = 1, Green = 0x1234, Blue = 0xFFFF };

struct Nested {
    Pod pod;
    std::array<u8, 3> bytes;
    Colour colour;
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

/// Reads what WriteSample wrote; returns the archive's final Ok().
bool ReadSample(std::span<const u8> body) {
    Archive in = Archive::ForRead(body);
    {
        SectionScope s{in, TagA, 1, 2};
        u32 value = 0;
        std::string text;
        std::vector<u16> list;
        Pod pod{};
        in.Do(value);
        in.Do(text);
        in.Do(list);
        in.Do(pod);
    }
    {
        SectionScope s{in, TagB, 1, 1};
        u32 size = 0;
        in.Do(size);
        void(in.ReadSpan(size));
    }
    return in.Ok();
}

std::vector<u8> SampleBody() {
    Archive out = Archive::ForWrite();
    WriteSample(out);
    return out.TakeBuffer();
}

template <typename T>
void PutAt(std::vector<u8>& data, size_t offset, T value) {
    REQUIRE(offset <= data.size());
    REQUIRE(data.size() - offset >= sizeof(T));
    std::memcpy(data.data() + offset, &value, sizeof(T));
}

} // namespace

TEST_CASE("SaveState archive round trip", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();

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

TEST_CASE("SaveState archive round trips every primitive type", "[common][savestate]") {
    u8 v_u8 = 0xFE;
    s8 v_s8 = -100;
    u16 v_u16 = 0xBEEF;
    s16 v_s16 = -30000;
    u32 v_u32 = 0xDEADBEEF;
    s32 v_s32 = std::numeric_limits<s32>::min();
    u64 v_u64 = std::numeric_limits<u64>::max();
    s64 v_s64 = -0x123456789ABCDEFLL;
    float v_f32 = -0.25f;
    double v_f64 = 3.141592653589793;
    bool v_true = true;
    bool v_false = false;
    Colour v_enum = Colour::Green;
    std::array<u32, 4> v_array{1, 2, 0xFFFFFFFF, 0};
    Nested v_nested{{9, 10, 11.0f}, {1, 2, 3}, Colour::Blue};
    std::vector<Nested> v_structs{v_nested, {{1, 2, 3.0f}, {4, 5, 6}, Colour::Red}};
    std::vector<u64> v_empty_vector;
    std::string v_empty_string;
    std::string v_binary_string{"a\0b\xFF", 4};
    std::array<u8, 5> v_raw{5, 4, 3, 2, 1};
    std::vector<u8> v_big(256 * 1024);
    for (size_t i = 0; i < v_big.size(); ++i) {
        v_big[i] = static_cast<u8>(i * 31);
    }

    Archive out = Archive::ForWrite();
    REQUIRE(out.IsWriting());
    REQUIRE(out.GetMode() == Archive::Mode::Write);
    {
        SectionScope s{out, TagA, 1, 7};
        REQUIRE(s.Version() == 7);
        out.Do(v_u8);
        out.Do(v_s8);
        out.Do(v_u16);
        out.Do(v_s16);
        out.Do(v_u32);
        out.Do(v_s32);
        out.Do(v_u64);
        out.Do(v_s64);
        out.Do(v_f32);
        out.Do(v_f64);
        out.Do(v_true);
        out.Do(v_false);
        out.Do(v_enum);
        out.Do(v_array);
        out.Do(v_nested);
        out.Do(v_structs);
        out.Do(v_empty_vector);
        out.Do(v_empty_string);
        out.Do(v_binary_string);
        out.DoBytes(v_raw.data(), v_raw.size());
        out.DoBytes(nullptr, 0);
        u64 big_size = v_big.size();
        out.Do(big_size);
        out.WriteSpan(v_big);
        out.WriteSpan({});
    }
    REQUIRE(out.Ok());
    const std::vector<u8> body = out.TakeBuffer();
    REQUIRE(out.Ok());

    Archive in = Archive::ForRead(body);
    REQUIRE(in.IsReading());
    REQUIRE(in.GetMode() == Archive::Mode::Read);
    {
        SectionScope s{in, TagA, 1, 7};
        REQUIRE(s.Version() == 7);
        u8 r_u8{};
        s8 r_s8{};
        u16 r_u16{};
        s16 r_s16{};
        u32 r_u32{};
        s32 r_s32{};
        u64 r_u64{};
        s64 r_s64{};
        float r_f32{};
        double r_f64{};
        bool r_true = false;
        bool r_false = true;
        Colour r_enum{};
        std::array<u32, 4> r_array{};
        Nested r_nested{};
        std::vector<Nested> r_structs;
        std::vector<u64> r_empty_vector{1, 2, 3};
        std::string r_empty_string = "not empty";
        std::string r_binary_string;
        std::array<u8, 5> r_raw{};
        u64 r_big_size = 0;
        in.Do(r_u8);
        in.Do(r_s8);
        in.Do(r_u16);
        in.Do(r_s16);
        in.Do(r_u32);
        in.Do(r_s32);
        in.Do(r_u64);
        in.Do(r_s64);
        in.Do(r_f32);
        in.Do(r_f64);
        in.Do(r_true);
        in.Do(r_false);
        in.Do(r_enum);
        in.Do(r_array);
        in.Do(r_nested);
        in.Do(r_structs);
        in.Do(r_empty_vector);
        in.Do(r_empty_string);
        in.Do(r_binary_string);
        in.DoBytes(r_raw.data(), r_raw.size());
        in.DoBytes(nullptr, 0);
        in.Do(r_big_size);
        const auto r_big = in.ReadSpan(static_cast<size_t>(r_big_size));
        const auto r_none = in.ReadSpan(0);
        REQUIRE(in.Ok());

        CHECK(r_u8 == v_u8);
        CHECK(r_s8 == v_s8);
        CHECK(r_u16 == v_u16);
        CHECK(r_s16 == v_s16);
        CHECK(r_u32 == v_u32);
        CHECK(r_s32 == v_s32);
        CHECK(r_u64 == v_u64);
        CHECK(r_s64 == v_s64);
        CHECK(r_f32 == v_f32);
        CHECK(r_f64 == v_f64);
        CHECK(r_true);
        CHECK_FALSE(r_false);
        CHECK(r_enum == Colour::Green);
        CHECK(r_array == v_array);
        CHECK(std::memcmp(&r_nested, &v_nested, sizeof(Nested)) == 0);
        REQUIRE(r_structs.size() == 2);
        CHECK(r_structs[1].colour == Colour::Red);
        CHECK(r_structs[1].bytes == std::array<u8, 3>{4, 5, 6});
        CHECK(r_structs[0].pod.c == 11.0f);
        CHECK(r_empty_vector.empty());
        CHECK(r_empty_string.empty());
        CHECK(r_binary_string == v_binary_string);
        CHECK(r_binary_string.size() == 4);
        CHECK(r_raw == v_raw);
        REQUIRE(r_big.size() == v_big.size());
        CHECK(std::equal(r_big.begin(), r_big.end(), v_big.begin()));
        CHECK(r_none.empty());
    }
    REQUIRE(in.Ok());
    REQUIRE(in.Remaining() == 0);
}

TEST_CASE("SaveState archive section layout on disk", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    {
        SectionScope s{out, MakeTag("ABCD"), 1, 3};
        u32 value = 0x11223344;
        out.Do(value);
    }
    const std::vector<u8> body = out.TakeBuffer();
    REQUIRE(body.size() == SectionHeaderBytes + 4);

    // [tag u32 little-endian][version u32][payload size u64][payload]
    CHECK(body[0] == 'A');
    CHECK(body[3] == 'D');
    u32 version = 0;
    u64 size = 0;
    std::memcpy(&version, body.data() + 4, 4);
    std::memcpy(&size, body.data() + 8, 8);
    CHECK(version == 3);
    CHECK(size == 4);
}

TEST_CASE("SaveState archive tags", "[common][savestate]") {
    CHECK(MakeTag("PMEM") == (u32('P') | (u32('M') << 8) | (u32('E') << 16) | (u32('M') << 24)));
    CHECK(TagToString(MakeTag("KRNL")) == "KRNL");
    CHECK(TagToString(0x00FF0A41) == "A???");
}

TEST_CASE("SaveState archive nested sections", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    {
        SectionScope outer{out, TagA, 1, 1};
        u32 before = 1;
        out.Do(before);
        {
            SectionScope inner{out, TagNested, 1, 4};
            std::string text = "inner";
            out.Do(text);
        }
        u32 after = 2;
        out.Do(after);
    }
    {
        SectionScope s{out, TagB, 1, 1};
    }
    REQUIRE(out.Ok());
    const std::vector<u8> body = out.TakeBuffer();

    SECTION("read fully") {
        Archive in = Archive::ForRead(body);
        {
            SectionScope outer{in, TagA, 1, 1};
            u32 before = 0;
            in.Do(before);
            CHECK(before == 1);
            {
                SectionScope inner{in, TagNested, 1, 4};
                REQUIRE(inner.Version() == 4);
                std::string text;
                in.Do(text);
                CHECK(text == "inner");
            }
            u32 after = 0;
            in.Do(after);
            CHECK(after == 2);
        }
        SectionScope b{in, TagB, 1, 1};
        CHECK(b);
        CHECK(in.Ok());
    }

    SECTION("an inner section an older reader does not know is skipped") {
        Archive in = Archive::ForRead(body);
        {
            SectionScope outer{in, TagA, 1, 1};
            u32 before = 0;
            in.Do(before);
            REQUIRE(in.PeekSectionTag() == TagNested);
            in.SkipSection();
            u32 after = 0;
            in.Do(after);
            CHECK(after == 2);
        }
        SectionScope b{in, TagB, 1, 1};
        CHECK(b);
        CHECK(in.Ok());
    }

    SECTION("an inner section left half read is skipped to its end") {
        Archive in = Archive::ForRead(body);
        {
            SectionScope outer{in, TagA, 1, 1};
            u32 before = 0;
            in.Do(before);
            {
                SectionScope inner{in, TagNested, 1, 4};
                u64 length = 0;
                in.Do(length); // only the string length
            }
            u32 after = 0;
            in.Do(after);
            CHECK(after == 2);
        }
        CHECK(in.Ok());
    }
}

TEST_CASE("SaveState archive section handling", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();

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
        in.SkipSection();
        REQUIRE(in.Ok());
        REQUIRE(in.Remaining() == 0);
        REQUIRE(!in.PeekSectionTag().has_value());
    }

    SECTION("a newer section version than supported is refused") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagA, 1, 1};
        REQUIRE(!s);
        REQUIRE(s.Version() == 0);
        REQUIRE(!in.Ok());
        REQUIRE(in.Error().find("version") != std::string::npos);
    }

    SECTION("an older section version than supported is refused") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagA, 3, 5};
        REQUIRE(!s);
        REQUIRE(!in.Ok());
    }

    SECTION("an older but supported version is returned to the reader") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagA, 1, 9};
        REQUIRE(s.Version() == 2);
        REQUIRE(in.Ok());
    }

    SECTION("a wrong tag is refused and later reads do nothing") {
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagB, 1, 1};
        REQUIRE(!s);
        u32 value = 99;
        in.Do(value);
        REQUIRE(value == 99);
        REQUIRE(!in.Ok());
        REQUIRE(in.Error().find("TSTB") != std::string::npos);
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

    SECTION("reading past the end of a section fails at its end") {
        Archive out = Archive::ForWrite();
        {
            SectionScope s{out, TagA, 1, 1};
            u32 value = 1;
            out.Do(value);
        }
        {
            SectionScope s{out, TagB, 1, 1};
            u64 value = 2;
            out.Do(value);
        }
        const std::vector<u8> two = out.TakeBuffer();
        Archive in = Archive::ForRead(two);
        {
            SectionScope s{in, TagA, 1, 1};
            u64 too_big = 0; // reads into the next section's header
            in.Do(too_big);
            REQUIRE(in.Ok());
        }
        REQUIRE(!in.Ok());
        REQUIRE(in.Error().find("overrun") != std::string::npos);
    }
}

TEST_CASE("SaveState archive skips unknown sections", "[common][savestate]") {
    Archive out = Archive::ForWrite();
    {
        SectionScope s{out, TagA, 1, 1};
        u32 value = 0xA;
        out.Do(value);
    }
    {
        // A section from a newer writer that this reader does not know.
        SectionScope s{out, TagUnknown, 1, 42};
        const std::vector<u8> junk(333, 0x5A);
        out.WriteSpan(junk);
    }
    {
        SectionScope s{out, TagB, 1, 1};
        u32 value = 0xB;
        out.Do(value);
    }
    const std::vector<u8> body = out.TakeBuffer();

    Archive in = Archive::ForRead(body);
    std::vector<u32> values;
    while (const auto tag = in.PeekSectionTag()) {
        if (*tag != TagA && *tag != TagB) {
            in.SkipSection();
            continue;
        }
        SectionScope s{in, *tag, 1, 1};
        REQUIRE(s);
        u32 value = 0;
        in.Do(value);
        values.push_back(value);
    }
    REQUIRE(in.Ok());
    REQUIRE(in.Remaining() == 0);
    REQUIRE(values == std::vector<u32>{0xA, 0xB});
}

TEST_CASE("SaveState archive refuses truncated input at every length", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();
    REQUIRE(ReadSample(body));
    for (size_t length = 0; length < body.size(); ++length) {
        const std::span<const u8> prefix{body.data(), length};
        INFO("prefix length " << length);
        REQUIRE_FALSE(ReadSample(prefix));
    }
}

TEST_CASE("SaveState archive size limits", "[common][savestate]") {
    SECTION("a vector count larger than the data is refused without allocating") {
        std::vector<u8> data(sizeof(u64) + 8);
        PutAt<u64>(data, 0, std::numeric_limits<u64>::max() / 2);
        Archive in = Archive::ForRead(data);
        std::vector<u32> values{7};
        in.Do(values);
        REQUIRE(!in.Ok());
        REQUIRE(in.Error().find("vector") != std::string::npos);
        REQUIRE(values.capacity() < 1024);
    }

    SECTION("a vector that fits exactly is accepted") {
        std::vector<u8> data(sizeof(u64) + 3 * sizeof(u32));
        PutAt<u64>(data, 0, 3);
        PutAt<u32>(data, 8, 10);
        PutAt<u32>(data, 12, 20);
        PutAt<u32>(data, 16, 30);
        Archive in = Archive::ForRead(data);
        std::vector<u32> values;
        in.Do(values);
        REQUIRE(in.Ok());
        REQUIRE(values == std::vector<u32>{10, 20, 30});
    }

    SECTION("a vector one element too long is refused") {
        std::vector<u8> data(sizeof(u64) + 3 * sizeof(u32));
        PutAt<u64>(data, 0, 4);
        Archive in = Archive::ForRead(data);
        std::vector<u32> values;
        in.Do(values);
        REQUIRE(!in.Ok());
    }

    SECTION("a string length larger than the data is refused") {
        std::vector<u8> data(sizeof(u64) + 4, 'x');
        PutAt<u64>(data, 0, u64{1} << 40);
        Archive in = Archive::ForRead(data);
        std::string text = "keep";
        in.Do(text);
        REQUIRE(!in.Ok());
        REQUIRE(in.Error().find("string") != std::string::npos);
    }

    SECTION("a section size larger than the data is refused") {
        std::vector<u8> body = SampleBody();
        PutAt<u64>(body, 8, u64{body.size()}); // first section claims the whole body + header
        Archive in = Archive::ForRead(body);
        SectionScope s{in, TagA, 1, 2};
        REQUIRE(!s);
        REQUIRE(!in.Ok());
    }

    SECTION("skipping a section whose size exceeds the data fails") {
        std::vector<u8> body = SampleBody();
        PutAt<u64>(body, 8, std::numeric_limits<u64>::max());
        Archive in = Archive::ForRead(body);
        in.SkipSection();
        REQUIRE(!in.Ok());
        REQUIRE(in.Position() == 0);
    }

    SECTION("fewer bytes than a section header hold no section") {
        const std::vector<u8> body = SampleBody();
        const std::vector<u8> stub(body.begin(), body.begin() + SectionHeaderBytes - 1);
        Archive in = Archive::ForRead(stub);
        REQUIRE(!in.PeekSectionTag().has_value());
        REQUIRE(in.Ok());
        in.SkipSection();
        REQUIRE(!in.Ok());
    }

    SECTION("a span past the end is refused") {
        const std::vector<u8> data(10);
        Archive in = Archive::ForRead(data);
        REQUIRE(in.ReadSpan(11).empty());
        REQUIRE(!in.Ok());
        REQUIRE(in.Position() == 0);
    }
}

TEST_CASE("SaveState archive misuse and sticky errors", "[common][savestate]") {
    SECTION("the first error is kept") {
        Archive in = Archive::ForRead({});
        u32 value = 0;
        in.Do(value);
        const std::string first = in.Error();
        REQUIRE(!first.empty());
        in.Fail("second");
        REQUIRE(in.Error() == first);
        REQUIRE(in.PeekSectionTag() == std::nullopt);
    }

    SECTION("an empty failure message still fails") {
        Archive ar = Archive::ForWrite();
        ar.Fail("");
        REQUIRE(!ar.Ok());
        REQUIRE(!ar.Error().empty());
    }

    SECTION("writes after a failure are dropped") {
        Archive ar = Archive::ForWrite();
        u32 value = 1;
        ar.Do(value);
        ar.Fail("stop");
        ar.Do(value);
        ar.WriteSpan(std::vector<u8>(8));
        REQUIRE(ar.BeginSection(TagA, 1, 1) == 0);
        REQUIRE(ar.Position() == sizeof(u32));
    }

    SECTION("EndSection without a section fails") {
        Archive ar = Archive::ForWrite();
        ar.EndSection();
        REQUIRE(!ar.Ok());
    }

    SECTION("taking the buffer with a section open fails") {
        Archive ar = Archive::ForWrite();
        REQUIRE(ar.BeginSection(TagA, 1, 1) == 1);
        void(ar.TakeBuffer());
        REQUIRE(!ar.Ok());
    }

    SECTION("WriteSpan on a reader and ReadSpan on a writer fail") {
        const std::vector<u8> data(4);
        Archive in = Archive::ForRead(data);
        in.WriteSpan(data);
        REQUIRE(!in.Ok());
        Archive out = Archive::ForWrite();
        REQUIRE(out.ReadSpan(1).empty());
        REQUIRE(!out.Ok());
    }

    SECTION("a writer has no tag to peek and nothing remaining") {
        Archive out = Archive::ForWrite();
        WriteSample(out);
        REQUIRE(out.Remaining() == 0);
        REQUIRE(!out.PeekSectionTag().has_value());
    }
}

TEST_CASE("SaveState file container", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();

    FileHeader header{};
    header.program_id = 0x0100000000010000ULL;
    CopyString(header.build_revision, "abc123");

    for (const bool compress : {false, true}) {
        INFO("compress " << compress);
        const std::vector<u8> file = PackFile(header, body, compress);
        REQUIRE(file.size() >= sizeof(FileHeader));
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

TEST_CASE("SaveState file header fields", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();
    FileHeader header{};
    header.magic = {'N', 'O', 'P', 'E'};
    header.format_version = 77;
    header.header_size = 1;
    header.body_size = 5;
    header.flags = FileHeader::FlagBodyCompressed | (1u << 7);
    header.created_unix_seconds = 1'800'000'000;
    CopyString(header.build_version, "Eglantine test");

    const std::vector<u8> plain = PackFile(header, body, false);
    REQUIRE(plain.size() == sizeof(FileHeader) + body.size());
    FileHeader stored{};
    std::memcpy(&stored, plain.data(), sizeof(FileHeader));
    // PackFile owns magic, format, header size, body size and the compression flag.
    CHECK(stored.magic == FileHeader::Magic);
    CHECK(stored.format_version == FileHeader::CurrentFormatVersion);
    CHECK(stored.header_size == sizeof(FileHeader));
    CHECK(stored.body_size == body.size());
    CHECK((stored.flags & FileHeader::FlagBodyCompressed) == 0);
    CHECK((stored.flags & (1u << 7)) != 0);
    CHECK(stored.created_unix_seconds == 1'800'000'000);
    CHECK(ViewString(stored.build_version) == "Eglantine test");

    const std::vector<u8> packed = PackFile(header, body, true);
    REQUIRE(packed.size() >= sizeof(FileHeader));
    std::memcpy(&stored, packed.data(), sizeof(FileHeader));
    CHECK((stored.flags & FileHeader::FlagBodyCompressed) != 0);
    CHECK(packed.size() < plain.size()); // the sample's 1000-byte run compresses
}

TEST_CASE("SaveState file refusals", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();
    const FileHeader header{};
    FileHeader read_header{};
    std::vector<u8> read_body;

    SECTION("format version mismatch") {
        for (const bool compress : {false, true}) {
            std::vector<u8> file = PackFile(header, body, compress);
            PutAt<u32>(file, offsetof(FileHeader, format_version),
                       FileHeader::CurrentFormatVersion + 1);
            CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::UnsupportedFormat);
            PutAt<u32>(file, offsetof(FileHeader, format_version), 0);
            CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::UnsupportedFormat);
        }
    }

    SECTION("header size mismatch") {
        std::vector<u8> file = PackFile(header, body, false);
        PutAt<u32>(file, offsetof(FileHeader, header_size), u32{sizeof(FileHeader) + 8});
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::UnsupportedFormat);
    }

    SECTION("every magic byte is checked") {
        for (size_t i = 0; i < FileHeader::Magic.size(); ++i) {
            std::vector<u8> file = PackFile(header, body, false);
            REQUIRE(file.size() >= sizeof(FileHeader));
            file[i] ^= 0x20;
            CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::BadMagic);
        }
    }

    SECTION("a file shorter than the header") {
        const std::vector<u8> file = PackFile(header, body, false);
        REQUIRE(file.size() >= sizeof(FileHeader));
        CHECK(UnpackFile({}, "", read_header, read_body) == FileCheck::TooShort);
        const std::span<const u8> almost{file.data(), sizeof(FileHeader) - 1};
        CHECK(UnpackFile(almost, "", read_header, read_body) == FileCheck::TooShort);
    }

    SECTION("a truncated uncompressed body") {
        const std::vector<u8> file = PackFile(header, body, false);
        REQUIRE(file.size() == sizeof(FileHeader) + body.size());
        for (const size_t cut : {size_t{1}, body.size() / 2, body.size()}) {
            const std::span<const u8> truncated{file.data(), file.size() - cut};
            CHECK(UnpackFile(truncated, "", read_header, read_body) == FileCheck::Corrupt);
        }
    }

    SECTION("trailing bytes after an uncompressed body") {
        std::vector<u8> file = PackFile(header, body, false);
        file.push_back(0);
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
    }

    SECTION("an uncompressed body size far beyond the file") {
        std::vector<u8> file = PackFile(header, body, false);
        PutAt<u64>(file, offsetof(FileHeader, body_size), u64{1} << 62);
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
    }

    SECTION("a truncated compressed body") {
        const std::vector<u8> file = PackFile(header, body, true);
        REQUIRE(file.size() > sizeof(FileHeader) + 4);
        const std::span<const u8> truncated{file.data(), file.size() - 4};
        CHECK(UnpackFile(truncated, "", read_header, read_body) == FileCheck::Corrupt);
        CHECK(read_body.empty());
    }

    SECTION("a compressed body whose size differs from the header") {
        std::vector<u8> file = PackFile(header, body, true);
        PutAt<u64>(file, offsetof(FileHeader, body_size), u64{body.size() + 1});
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
        PutAt<u64>(file, offsetof(FileHeader, body_size), u64{body.size() - 1});
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
        PutAt<u64>(file, offsetof(FileHeader, body_size), u64{1} << 40);
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
    }

    SECTION("a damaged compressed body") {
        std::vector<u8> file = PackFile(header, body, true);
        REQUIRE(file.size() > sizeof(FileHeader));
        for (size_t i = sizeof(FileHeader); i < file.size(); ++i) {
            file[i] = 0xEE;
        }
        CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Corrupt);
    }

    SECTION("an empty body round trips") {
        for (const bool compress : {false, true}) {
            const std::vector<u8> file = PackFile(header, {}, compress);
            read_body.assign(3, 1);
            CHECK(UnpackFile(file, "", read_header, read_body) == FileCheck::Ok);
            CHECK(read_body.empty());
        }
    }
}

TEST_CASE("SaveState file check strings", "[common][savestate]") {
    const std::array checks{FileCheck::Ok,          FileCheck::TooShort,
                            FileCheck::BadMagic,    FileCheck::UnsupportedFormat,
                            FileCheck::BuildMismatch, FileCheck::Corrupt};
    std::vector<std::string_view> seen;
    for (const FileCheck check : checks) {
        const std::string_view text = FileCheckToString(check);
        CHECK(!text.empty());
        CHECK(text != "unknown");
        CHECK(std::find(seen.begin(), seen.end(), text) == seen.end());
        seen.push_back(text);
    }
    CHECK(FileCheckToString(static_cast<FileCheck>(200)) == "unknown");
}

TEST_CASE("SaveState fixed string helpers", "[common][savestate]") {
    std::array<char, 8> small{};
    CopyString(small, "abc");
    CHECK(ViewString(small) == "abc");
    CopyString(small, "0123456789");
    CHECK(ViewString(small) == "0123456"); // truncated, NUL kept
    CHECK(small[7] == '\0');
    CopyString(small, "");
    CHECK(ViewString(small).empty());

    std::array<char, 4> full{'w', 'x', 'y', 'z'}; // no NUL: the view stops at the array end
    CHECK(ViewString(full) == "wxyz");
}

TEST_CASE("SaveState file view", "[common][savestate]") {
    const std::vector<u8> body = SampleBody();
    FileHeader header{};
    header.code_aslr_offset = 0x4bb000;
    header.flags |= FileHeader::FlagHasCodeAslrOffset;
    CopyString(header.build_revision, "abc123");

    for (const bool compress : {false, true}) {
        INFO("compress " << compress);
        const std::vector<u8> file = PackFile(header, body, compress);
        REQUIRE(file.size() >= sizeof(FileHeader));
        FileHeader read_header{};
        std::vector<u8> storage;
        std::span<const u8> view;
        REQUIRE(UnpackFileView(file, "abc123", read_header, storage, view) == FileCheck::Ok);
        REQUIRE(std::vector<u8>(view.begin(), view.end()) == body);
        REQUIRE(read_header.code_aslr_offset == 0x4bb000);
        REQUIRE((read_header.flags & FileHeader::FlagHasCodeAslrOffset) != 0);
        if (compress) {
            REQUIRE(view.data() == storage.data());
        } else {
            // An uncompressed body is not copied: the view points into the file.
            REQUIRE(storage.empty());
            REQUIRE(view.data() == file.data() + sizeof(FileHeader));
        }
        REQUIRE(UnpackFileView(file, "other", read_header, storage, view) ==
                FileCheck::BuildMismatch);
        REQUIRE(view.empty());
    }
}
