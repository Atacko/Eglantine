// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later


#include <catch2/catch_test_macros.hpp>

#include <opus.h>
#include <opus_multistream.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include <fmt/format.h>

#include "common/fs/fs_util.h"
#include "core/file_sys/music_extract.h"
#include "core/file_sys/nup_writer.h"

namespace {

namespace fs = std::filesystem;

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("music-test-" +
                     std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempDir() {
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void Put(const fs::path& p, std::string_view value) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << value;
}

std::string ReadAll(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void Put16(std::string& out, std::size_t at, u16 value) {
    std::memcpy(out.data() + at, &value, sizeof(value));
}

void Put32(std::string& out, std::size_t at, s32 value) {
    std::memcpy(out.data() + at, &value, sizeof(value));
}

std::vector<s16> NibblePattern(s16 start, u32 count) {
    std::vector<s16> out;
    for (u32 i = 0; i < count; ++i) {
        s16 value = static_cast<s16>(((start % 16) + 16 + static_cast<s16>(i)) % 16);
        if (value > 7) {
            value = static_cast<s16>(value - 16);
        }
        out.push_back(value);
    }
    return out;
}

u8 NibbleOf(s16 sample) {
    return sample >= 0 ? static_cast<u8>(sample) : static_cast<u8>(sample + 16);
}

std::string MakeDspBwav(const std::vector<s16>& left, const std::vector<s16>& right,
                        s32 loop_start = -1, s32 loop_end = -1) {
    REQUIRE(left.size() == 28);
    REQUIRE(right.size() == 28);
    for (const s16 sample : left) {
        REQUIRE(sample >= -8);
        REQUIRE(sample <= 7);
    }
    constexpr u32 kDataStart = 0xC0;
    constexpr u32 kInterleave = 2 * 8;
    std::string out(0xC0 + kInterleave * 2, '\0');
    std::memcpy(out.data(), "BWAV", 4);
    Put16(out, 0x04, 0xFEFF);
    Put16(out, 0x06, 0x0001);
    Put16(out, 0x0e, 2);
    for (u16 ch = 0; ch < 2; ++ch) {
        const std::size_t base = 0x10 + 0x4C * ch;
        const u32 own_start = kDataStart + ch * kInterleave;
        Put16(out, base + 0x00, 1);
        Put32(out, base + 0x04, 48000);
        Put32(out, base + 0x0c, 28);
        Put32(out, base + 0x30, own_start);
        Put32(out, base + 0x34, own_start);
        Put32(out, base + 0x38, 1);
        Put32(out, base + 0x3c, loop_end);
        Put32(out, base + 0x40, loop_start);
        Put16(out, base + 0x46, 0);
        Put16(out, base + 0x48, 0);
    }
    Put32(out, 0x8C, kDataStart + kInterleave);
    const auto channel_data = [&](u16 ch) {
        const std::vector<s16>& samples = ch == 0 ? left : right;
        std::size_t at = kDataStart + ch * kInterleave;
        for (u32 frame = 0; frame < 2; ++frame) {
            out[at++] = '\x00';
            for (u32 pair = 0; pair < 7; ++pair) {
                const s16 high = samples[frame * 14 + pair * 2];
                const s16 low = samples[frame * 14 + pair * 2 + 1];
                out[at++] = static_cast<char>((NibbleOf(high) << 4) | NibbleOf(low));
            }
        }
    };
    channel_data(0);
    channel_data(1);
    return out;
}

std::string MakePcm16Bwav(const std::vector<s16>& left, const std::vector<s16>& right) {
    REQUIRE(left.size() == 28);
    REQUIRE(right.size() == 28);
    constexpr u32 kDataStart = 0xC0;
    constexpr u32 kInterleave = 2 * 28;
    std::string out(0xC0 + kInterleave * 2, '\0');
    std::memcpy(out.data(), "BWAV", 4);
    Put16(out, 0x04, 0xFEFF);
    Put16(out, 0x06, 0x0001);
    Put16(out, 0x0e, 2);
    for (u16 ch = 0; ch < 2; ++ch) {
        const std::size_t base = 0x10 + 0x4C * ch;
        const u32 own_start = kDataStart + ch * kInterleave;
        Put16(out, base + 0x00, 0);
        Put32(out, base + 0x04, 32000);
        Put32(out, base + 0x0c, 28);
        Put32(out, base + 0x30, own_start);
        Put32(out, base + 0x34, own_start);
        Put32(out, base + 0x38, 1);
        Put32(out, base + 0x3c, -1);
    }
    Put32(out, 0x8C, kDataStart + kInterleave);
    std::size_t at = kDataStart;
    for (const s16 sample : left) {
        std::memcpy(out.data() + at, &sample, sizeof(s16));
        at += sizeof(s16);
    }
    for (const s16 sample : right) {
        std::memcpy(out.data() + at, &sample, sizeof(s16));
        at += sizeof(s16);
    }
    return out;
}

std::vector<s16> Ramp(s16 first, s16 step, u32 count) {
    std::vector<s16> out;
    s16 value = first;
    for (u32 i = 0; i < count; ++i) {
        out.push_back(value);
        value = static_cast<s16>(value + step);
    }
    return out;
}

std::vector<s16> Interleave(const std::vector<s16>& left, const std::vector<s16>& right) {
    std::vector<s16> out;
    out.reserve(left.size() * 2);
    for (u32 i = 0; i < left.size(); ++i) {
        out.push_back(left[i]);
        out.push_back(right[i]);
    }
    return out;
}

std::string PcmPayload(const std::vector<s16>& pcm) {
    return std::string(reinterpret_cast<const char*>(pcm.data()), pcm.size() * sizeof(s16));
}

constexpr u64 TitleId = 0x0400ABCD00020000ULL;

std::string Npdm(u64 program_id) {
    std::string npdm(0x100, '\0');
    npdm.replace(0x80, 4, "ACI0");
    for (int i = 0; i < 8; ++i) {
        npdm[0x90 + i] = static_cast<char>(program_id >> (8 * i));
    }
    return npdm;
}

fs::path MakeDump(const fs::path& root) {
    const fs::path base = root / "base";
    const fs::path stream = base / "romfs/Sound/Resource/Stream";
    Put(base / "exefs/main", "main");
    Put(base / "exefs/main.npdm", Npdm(TitleId));
    Put(base / "romfs/readme.txt", "not audio");
    Put(stream / "BGM_Main.bwav",
        MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28), 14, 28));
    Put(stream / "Dm_Title_0005.bwav", MakeDspBwav(NibblePattern(2, 28), NibblePattern(10, 28)));
    Put(stream / "ExampleMelody_Test.bwav",
        MakeDspBwav(NibblePattern(3, 28), NibblePattern(11, 28)));
    Put(stream / "SE_Ignored.bwav", MakeDspBwav(NibblePattern(4, 28), NibblePattern(12, 28)));
    Put(stream / "NV_Ignored.bwav", MakeDspBwav(NibblePattern(5, 28), NibblePattern(13, 28)));
    Put(stream / "IgnoreMe.bwav", MakeDspBwav(NibblePattern(6, 28), NibblePattern(14, 28)));
    const fs::path update = root / "updates" / "7" / "romfs/Sound/Resource/Stream";
    Put(root / "updates" / "7" / "exefs/main", "update main");
    Put(root / "updates" / "7" / "exefs/main.npdm", Npdm(TitleId));
    Put(update / "BGM_Main.bwav", MakePcm16Bwav(Ramp(7, 1, 28), Ramp(-7, -1, 28)));
    Put(update / "BGM_New.bwav",
        MakeDspBwav(NibblePattern(8, 28), NibblePattern(0, 28), 5, 28));
    return base / "exefs/main";
}

std::string WavOf(const fs::path& out_dir, std::string_view name) {
    return ReadAll(out_dir / fmt::format("{}.wav", name));
}

constexpr std::array<u8, 67> kPng{
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49,
    0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06,
    0x00, 0x00, 0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44,
    0x41, 0x54, 0x78, 0x9C, 0x62, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01, 0x0D,
    0x0A, 0x2D, 0xB4, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42,
    0x60, 0x82,
};


u32 OggCrc(const u8* data, std::size_t size) {
    static const auto table = [] {
        std::array<u32, 256> out{};
        for (u32 i = 0; i < 256; ++i) {
            u32 value{i << 24};
            for (int bit = 0; bit < 8; ++bit) {
                value = (value & 0x80000000) != 0 ? (value << 1) ^ 0x04c11db7 : value << 1;
            }
            out[i] = value;
        }
        return out;
    }();
    u32 crc = 0;
    for (std::size_t i = 0; i < size; ++i) {
        crc = (crc << 8) ^ table[(crc >> 24) ^ data[i]];
    }
    return crc;
}

struct OggPage {
    u8 flags{};
    s64 granule{};
    std::vector<std::vector<u8>> packets;
};

std::vector<OggPage> ParseOgg(const std::string& bytes) {
    std::vector<OggPage> pages;
    std::vector<u8> carry;
    std::size_t at = 0;
    while (at < bytes.size()) {
        REQUIRE(bytes.size() - at >= 27);
        REQUIRE(std::memcmp(bytes.data() + at, "OggS", 4) == 0);
        REQUIRE(bytes[at + 4] == 0);
        OggPage page;
        page.flags = static_cast<u8>(bytes[at + 5]);
        std::memcpy(&page.granule, bytes.data() + at + 6, sizeof(page.granule));
        u32 serial{};
        std::memcpy(&serial, bytes.data() + at + 14, sizeof(serial));
        REQUIRE(serial != 0);
        u32 sequence{};
        std::memcpy(&sequence, bytes.data() + at + 18, sizeof(sequence));
        REQUIRE(sequence == pages.size());
        u32 stored_crc{};
        std::memcpy(&stored_crc, bytes.data() + at + 22, sizeof(stored_crc));
        const u8 segments = static_cast<u8>(bytes[at + 26]);
        REQUIRE(at + 27 + segments <= bytes.size());

        std::string page_bytes = bytes.substr(at, 27);
        std::memset(page_bytes.data() + 22, 0, 4);
        u32 body_size = 0;
        for (u8 segment = 0; segment < segments; ++segment) {
            const u8 lacing = static_cast<u8>(bytes[at + 27 + segment]);
            page_bytes.push_back(static_cast<char>(lacing));
            body_size += lacing;
        }
        REQUIRE(at + 27 + segments + body_size <= bytes.size());
        const std::string body = bytes.substr(at + 27 + segments, body_size);
        page_bytes.append(body);
        REQUIRE(OggCrc(reinterpret_cast<const u8*>(page_bytes.data()), page_bytes.size()) ==
                stored_crc);

        if (carry.empty()) {
            REQUIRE((page.flags & 0x01) == 0);
        } else {
            REQUIRE((page.flags & 0x01) != 0);
        }

        std::size_t offset = 0;
        for (u8 segment = 0; segment < segments; ++segment) {
            const u8 lacing = static_cast<u8>(bytes[at + 27 + segment]);
            carry.insert(carry.end(), body.begin() + offset, body.begin() + offset + lacing);
            offset += lacing;
            if (lacing < 255) {
                page.packets.push_back(std::move(carry));
                carry.clear();
            }
        }
        REQUIRE(offset == body_size);
        if (!carry.empty()) {
            REQUIRE(segments == 255);
        }
        pages.push_back(std::move(page));
        at += 27 + segments + body_size;
    }
    REQUIRE(carry.empty());
    return pages;
}

std::string Base64Decode(std::string_view text) {
    std::string out;
    u32 buffer = 0;
    int bits = 0;
    for (const char c : text) {
        u32 value;
        if (c >= 'A' && c <= 'Z') {
            value = static_cast<u32>(c - 'A');
        } else if (c >= 'a' && c <= 'z') {
            value = static_cast<u32>(c - 'a' + 26);
        } else if (c >= '0' && c <= '9') {
            value = static_cast<u32>(c - '0' + 52);
        } else if (c == '+') {
            value = 62;
        } else if (c == '/') {
            value = 63;
        } else {
            break;
        }
        buffer = (buffer << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<char>((buffer >> bits) & 0xFF));
        }
    }
    return out;
}

}

TEST_CASE("FileSys::Music round-trips through a loose dump", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path main = MakeDump(dump_dir.path);

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), info));
    REQUIRE(info.stream_count == 4);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Bgm)] == 3);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Title)] == 1);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Cutscene)] == 0);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    const auto result =
        FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary, &error);
    REQUIRE(result == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 4);
    REQUIRE(summary.files_failed == 0);
    REQUIRE(summary.duplicates == 0);
    REQUIRE(error.empty());

    REQUIRE(fs::exists(out_dir.path / "Music/Main.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/New.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/Test.wav"));
    REQUIRE(fs::exists(out_dir.path / "Title/Title.wav"));
    REQUIRE(!fs::exists(out_dir.path / "SE_Ignored.wav"));
    REQUIRE(!fs::exists(out_dir.path / "NV_Ignored.wav"));
    REQUIRE(!fs::exists(out_dir.path / "IgnoreMe.wav"));

    const auto main_pcm = WavOf(out_dir.path / "Music", "Main");
    const auto expected_main = PcmPayload(Interleave(Ramp(7, 1, 28), Ramp(-7, -1, 28)));
    REQUIRE(main_pcm.size() > 44 + expected_main.size());
    REQUIRE(main_pcm.substr(44, expected_main.size()) == expected_main);
    REQUIRE(std::memcmp(main_pcm.data(), "RIFF", 4) == 0);
    REQUIRE(std::memcmp(main_pcm.data() + 8, "WAVE", 4) == 0);

    const auto new_pcm = WavOf(out_dir.path / "Music", "New");
    REQUIRE(new_pcm.substr(44, expected_main.size()) ==
            PcmPayload(Interleave(NibblePattern(8, 28), NibblePattern(0, 28))));

    u32 rate{};
    std::memcpy(&rate, main_pcm.data() + 24, sizeof(rate));
    REQUIRE(rate == 32000);

    u32 riff_size{};
    std::memcpy(&riff_size, main_pcm.data() + 4, sizeof(riff_size));
    REQUIRE(riff_size == main_pcm.size() - 8);

    FileSys::Music::SourceInfo again;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), again));
    REQUIRE(again.stream_count == info.stream_count);
    REQUIRE(again.stream_bytes == info.stream_bytes);

    REQUIRE(main_pcm.find("TIT2") != std::string::npos);
    REQUIRE(main_pcm.find("Main") != std::string::npos);
    REQUIRE(main_pcm.find(" - Original OST") != std::string::npos);

    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Main.bwav,Music/Main.wav,bgm,2,32000,0.001,,") !=
            std::string::npos);
    REQUIRE(manifest.find("BGM_New.bwav,Music/New.wav,bgm,2,48000,0.001,0.000,0.001,") !=
            std::string::npos);
    REQUIRE(manifest.find("Dm_Title_0005.bwav,Title/Title.wav,title,2,48000,") !=
            std::string::npos);
    REQUIRE(manifest.find("SE_Ignored") == std::string::npos);
}

TEST_CASE("FileSys::Music reads the selected program in a numbered loose dump", "[core][music]") {
    TempDir temp;
    const auto root = temp.path / u8"Wonder \u2013 \u30C6\u30B9\u30C8";
    const auto legacy = root / "base/program/0";
    Put(legacy / "exefs/main", "legacy main");
    Put(legacy / "exefs/main.npdm", Npdm(0x0100ABCD00010000ULL));
    Put(legacy / "romfs/Sound/Resource/Stream/BGM_Legacy.bwav", "legacy track");
    const auto native = root / "updates/327680/program/1";
    Put(native / "exefs/main", "native main");
    Put(native / "exefs/main.npdm", Npdm(0x0400ABCD00010001ULL));
    Put(native / u8"romfs/Sound/Resource/Stream/BGM_\u97F3\u697D.bwav",
        MakePcm16Bwav(Ramp(7, 1, 28), Ramp(-7, -1, 28)));

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(Common::FS::PathToUTF8String(native / "exefs"), info));
    REQUIRE(info.stream_count == 1);

    FileSys::Music::Options options;
    options.out_dir = temp.path / u8"Music \u2013 \u30C6\u30B9\u30C8";
    options.layout = FileSys::Music::Layout::Flat;
    options.encoding = FileSys::Music::Encoding::Wav;
    FileSys::Music::Summary summary;
    std::string error;
    const auto result = FileSys::Music::ExtractMusic(
        Common::FS::PathToUTF8String(native / "exefs/main"), options, {}, nullptr, &summary, &error);
    INFO(error);
    REQUIRE(result == FileSys::Music::Result::Success);
    REQUIRE(fs::is_regular_file(options.out_dir / u8"\u97F3\u697D.wav"));
}

TEST_CASE("FileSys::Music flat layout keeps every track in the output folder",
          "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path main = MakeDump(dump_dir.path);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::Flat;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(fs::exists(out_dir.path / "Main.wav"));
    REQUIRE(fs::exists(out_dir.path / "New.wav"));
    REQUIRE(fs::exists(out_dir.path / "Title.wav"));
    REQUIRE(fs::exists(out_dir.path / "Test.wav"));
}

TEST_CASE("FileSys::Music reads the same tracks from a packed NUP", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path main = MakeDump(dump_dir.path);
    const fs::path archive = dump_dir.path / "music.nup";
    std::string pack_error;
    REQUIRE(FileSys::Nup::PackDump(dump_dir.path, archive, {}, {}, nullptr, &pack_error) ==
            FileSys::Nup::PackResult::Success);

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(archive.string(), info));
    REQUIRE(info.stream_count == 4);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(archive.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 4);

    const auto main_pcm = WavOf(out_dir.path / "Music", "Main");
    REQUIRE(main_pcm.substr(44, 112) == PcmPayload(Interleave(Ramp(7, 1, 28), Ramp(-7, -1, 28))));
    REQUIRE(fs::exists(out_dir.path / "Title/Title.wav"));
}

TEST_CASE("FileSys::Music flags identical tracks and skips unknown sources",
          "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    const std::string bytes = MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28));
    Put(stream / "BGM_First.bwav", bytes);
    Put(stream / "BGM_Same.bwav", bytes);
    Put(stream / "BGM_Other.bwav", MakeDspBwav(NibblePattern(2, 28), NibblePattern(10, 28)));
    Put(stream / "BGM_Scene_Song_0001.bwav", bytes);
    Put(stream / "BGM_Scene_Song_0002.bwav", bytes);

    const fs::path main = dump_dir.path / "base/exefs/main";
    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), info));
    REQUIRE(info.stream_count == 5);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 5);
    REQUIRE(summary.duplicates == 3);
    REQUIRE(fs::exists(out_dir.path / "Music/Scene/Song 0001.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/Scene/Song 0002.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/First.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/Same.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/Other.wav"));
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Same.bwav,Music/Same.wav,bgm,2,48000,0.001,,") !=
            std::string::npos);
    REQUIRE(manifest.find("Music/First.wav") != std::string::npos);
    REQUIRE(manifest.find("BGM_Scene_Song_0001.bwav,Music/Scene/Song 0001.wav,") !=
            std::string::npos);
    REQUIRE(manifest.find("BGM_Scene_Song_0002.bwav,Music/Scene/Song 0002.wav,") !=
            std::string::npos);

    FileSys::Music::SourceInfo bad;
    REQUIRE(!FileSys::Music::ScanMusic((dump_dir.path / "base").string(), bad));
    REQUIRE(!FileSys::Music::ScanMusic((dump_dir.path / "missing.nup").string(), bad));
}

TEST_CASE("FileSys::Music separates demo streams and folds cue ids into names",
          "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_OpenField.bwav",
        MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));
    Put(stream / "BGM_Dm_OpenField_0005.bwav",
        MakeDspBwav(NibblePattern(2, 28), NibblePattern(10, 28)));
    Put(stream / "BGM_Dm_OpenField_0045.bwav",
        MakeDspBwav(NibblePattern(3, 28), NibblePattern(11, 28)));
    Put(stream / "BGM_Dm_Title_0010.bwav",
        MakeDspBwav(NibblePattern(4, 28), NibblePattern(12, 28)));
    Put(stream / "BGM_Title_Theme.bwav",
        MakeDspBwav(NibblePattern(5, 28), NibblePattern(13, 28)));
    const fs::path main = dump_dir.path / "base/exefs/main";

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), info));
    REQUIRE(info.stream_count == 5);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Bgm)] == 2);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Cutscene)] == 2);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Title)] == 1);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 5);
    REQUIRE(fs::exists(out_dir.path / "Music/OpenField.wav"));
    REQUIRE(fs::exists(out_dir.path / "Cutscenes/OpenField 0005.wav"));
    REQUIRE(fs::exists(out_dir.path / "Cutscenes/OpenField 0045.wav"));
    REQUIRE(fs::exists(out_dir.path / "Title/Title.wav"));
    REQUIRE(fs::exists(out_dir.path / "Music/Title/Theme.wav"));
    REQUIRE(!fs::exists(out_dir.path / "OpenField 1.wav"));
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Dm_OpenField_0005.bwav,Cutscenes/OpenField 0005.wav,cutscene,") !=
            std::string::npos);
    REQUIRE(manifest.find("BGM_Dm_OpenField_0045.bwav,Cutscenes/OpenField 0045.wav,cutscene,") !=
            std::string::npos);
    REQUIRE(manifest.find("BGM_Dm_Title_0010.bwav,Title/Title.wav,title,") != std::string::npos);
    REQUIRE(manifest.find("BGM_Title_Theme.bwav,Music/Title/Theme.wav,bgm,") != std::string::npos);
}

TEST_CASE("FileSys::Music reports cancellation and per-file failures", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Good.bwav", MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));
    Put(stream / "BGM_Bad.bwav", "not a bwav at all");

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(
                (dump_dir.path / "base/exefs/main").string(), options, {}, nullptr, &summary,
                &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);
    REQUIRE(summary.files_failed == 1);
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Bad.bwav,Music/Bad.wav,bgm,,,") != std::string::npos);
    REQUIRE(manifest.find("missing BWAV magic") != std::string::npos);

    Put(out_dir.path / "manifest.csv", "sentinel\n");
    std::atomic_bool cancel{true};
    FileSys::Music::Summary cancelled;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(), options,
                                         {}, &cancel, &cancelled, &error) ==
            FileSys::Music::Result::Cancelled);
    REQUIRE(cancelled.files_ok == 0);
    REQUIRE(ReadAll(out_dir.path / "manifest.csv") == "sentinel\n");
}

TEST_CASE("FileSys::Music tells a music-free dump apart from a bad source",
          "[core][music]") {
    TempDir dump_dir;
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(dump_dir.path / "base/romfs/credits.txt", "no audio here");

    const fs::path main = dump_dir.path / "base/exefs/main";
    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), info));
    REQUIRE(info.stream_count == 0);

    FileSys::Music::Options options;
    options.out_dir = dump_dir.path / "out";
    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::NoMusic);

    FileSys::Music::SourceInfo bad;
    REQUIRE(!FileSys::Music::ScanMusic((dump_dir.path / "base").string(), bad));
}

TEST_CASE("FileSys::Music refuses unsafe and linked output destinations",
          "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    TempDir link_target;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_.._Escape.bwav",
        MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));
    Put(stream / "BGM_Linked.bwav", MakeDspBwav(NibblePattern(2, 28), NibblePattern(10, 28)));
    Put(stream / "Dm_Good.bwav", MakeDspBwav(NibblePattern(3, 28), NibblePattern(11, 28)));
    std::error_code link_ec;
    std::filesystem::create_directory_symlink(link_target.path, out_dir.path / "Music");
    const fs::path main = dump_dir.path / "base/exefs/main";

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);
    REQUIRE(summary.files_failed == 2);
    REQUIRE(fs::exists(out_dir.path / "Cutscenes/Good.wav"));
    REQUIRE(!fs::exists(out_dir.path / "Escape.wav"));
    REQUIRE(fs::is_empty(link_target.path));
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_.._Escape.bwav,Music/../Escape,bgm,,,") != std::string::npos);
    REQUIRE(manifest.find("unsafe output name") != std::string::npos);
    REQUIRE(manifest.find("BGM_Linked.bwav,Music/Linked.wav,bgm,,,") != std::string::npos);
    REQUIRE(manifest.find("the output folder passes through a symlink") != std::string::npos);
}

TEST_CASE("FileSys::Music extracts a real NUP archive", "[core][music]") {
    const char* nup = std::getenv("EDEN_MUSIC_TEST_NUP");
    const char* out = std::getenv("EDEN_MUSIC_TEST_OUT");
    if (nup == nullptr || out == nullptr || *nup == '\0' || *out == '\0') {
        SKIP("set EDEN_MUSIC_TEST_NUP and EDEN_MUSIC_TEST_OUT to run this");
    }

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(nup, info));
    REQUIRE(info.stream_count > 0);

    FileSys::Music::Options options;
    options.out_dir = out;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding =
        std::getenv("EDEN_MUSIC_TEST_WAV") != nullptr ? FileSys::Music::Encoding::Wav
                                                      : FileSys::Music::Encoding::Opus;
    if (const char* cover = std::getenv("EDEN_MUSIC_TEST_COVER");
        cover != nullptr && *cover != '\0') {
        std::ifstream in(cover, std::ios::binary);
        options.cover_override = {std::istreambuf_iterator<char>(in), {}};
        REQUIRE(!options.cover_override.empty());
    }

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(nup, options, {}, nullptr, &summary, &error) ==
            FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok + summary.files_failed == info.stream_count);
    REQUIRE(summary.files_ok > 0);
    REQUIRE(fs::exists(options.out_dir / "manifest.csv"));
    fmt::print(stderr, "extracted {} stream(s), {} skipped (see manifest), {} duplicate(s), "
                       "title \"{}\"\n",
               summary.files_ok, summary.files_failed, summary.duplicates, info.game_title);
}


namespace {

std::vector<std::vector<u8>> EncodeOpusFrames(const std::vector<s16>& pcm) {
    int error = OPUS_OK;
    std::unique_ptr<OpusEncoder, decltype(&opus_encoder_destroy)> encoder{
        opus_encoder_create(48000, 1, OPUS_APPLICATION_AUDIO, &error),
        &opus_encoder_destroy};
    REQUIRE(encoder != nullptr);
    REQUIRE(error == OPUS_OK);
    opus_encoder_ctl(encoder.get(), OPUS_SET_BITRATE(96000));

    std::vector<u8> buffer(4000);
    std::vector<std::vector<u8>> packets;
    for (std::size_t off = 0; off + 960 <= pcm.size(); off += 960) {
        const int size = opus_encode(encoder.get(), pcm.data() + off, 960, buffer.data(),
                                     static_cast<opus_int32>(buffer.size()));
        REQUIRE(size > 0);
        packets.emplace_back(buffer.begin(), buffer.begin() + size);
    }
    return packets;
}

std::string MakeNxOpusStream(const std::vector<std::vector<u8>>& packets, u16 skip) {
    u32 data_size = 0;
    for (const auto& packet : packets) {
        data_size += 8 + static_cast<u32>(packet.size());
    }
    std::string stream(0x2C + data_size, '\0');
    Put32(stream, 0x00, 0x80000001);
    Put32(stream, 0x04, 0x24);
    stream[0x09] = 1;
    Put32(stream, 0x0c, 48000);
    Put32(stream, 0x10, 0x24);
    Put16(stream, 0x1c, skip);
    Put32(stream, 0x24, 0x80000004);
    Put32(stream, 0x28, data_size);
    std::size_t at = 0x2C;
    for (const auto& packet : packets) {
        const u32 size = static_cast<u32>(packet.size());
        stream[at++] = static_cast<char>(size >> 24);
        stream[at++] = static_cast<char>(size >> 16);
        stream[at++] = static_cast<char>(size >> 8);
        stream[at++] = static_cast<char>(size);
        at += 4;
        std::memcpy(stream.data() + at, packet.data(), packet.size());
        at += packet.size();
    }
    return stream;
}

std::string MakeNxOpusBwav(const std::string& left, const std::string& right, u16 skip,
                           s32 num_samples) {
    constexpr u32 kLeftStart = 0xC0;
    const u32 kRightStart = kLeftStart + static_cast<u32>(left.size());
    std::string out(kRightStart + right.size(), '\0');
    std::memcpy(out.data(), "BWAV", 4);
    Put16(out, 0x04, 0xFEFF);
    Put16(out, 0x06, 0x0001);
    Put16(out, 0x0e, 2);
    for (u16 ch = 0; ch < 2; ++ch) {
        const std::size_t base = 0x10 + 0x4C * ch;
        const u32 own_start = ch == 0 ? kLeftStart : kRightStart;
        Put16(out, base + 0x00, 2);
        Put32(out, base + 0x04, 48000);
        Put32(out, base + 0x0c, num_samples);
        Put32(out, base + 0x30, own_start);
        Put32(out, base + 0x34, own_start);
        Put32(out, base + 0x38, 1);
        Put32(out, base + 0x3c, -1);
    }
    std::memcpy(out.data() + kLeftStart, left.data(), left.size());
    std::memcpy(out.data() + kRightStart, right.data(), right.size());
    return out;
}

std::vector<s16> DecodeOpusFrames(const std::vector<std::vector<u8>>& packets, u16 skip,
                                  s32 take) {
    int error = OPUS_OK;
    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder{
        opus_decoder_create(48000, 1, &error), &opus_decoder_destroy};
    REQUIRE(decoder != nullptr);
    std::vector<s16> buffer(5760);
    std::vector<s16> all;
    for (const auto& packet : packets) {
        const int decoded = opus_decode(decoder.get(), packet.data(),
                                        static_cast<opus_int32>(packet.size()), buffer.data(),
                                        5760, 0);
        REQUIRE(decoded > 0);
        all.insert(all.end(), buffer.begin(), buffer.begin() + decoded);
    }
    REQUIRE(all.size() >= skip + static_cast<std::size_t>(take));
    return {all.begin() + skip, all.begin() + skip + take};
}

}

TEST_CASE("FileSys::Music decodes NXOpus BWAV streams", "[core][music]") {
    constexpr s32 kFrames = 4;
    constexpr s32 kFrameSamples = 960;
    constexpr u16 kSkip = 5;
    constexpr s32 kSamples = kFrames * kFrameSamples - kSkip;
    std::vector<s16> left(kFrames * kFrameSamples);
    std::vector<s16> right(kFrames * kFrameSamples);
    for (u32 i = 0; i < left.size(); ++i) {
        left[i] = static_cast<s16>(i % 1000);
        right[i] = static_cast<s16>(-800 + (i * 7) % 1600);
    }
    const auto left_packets = EncodeOpusFrames(left);
    const auto right_packets = EncodeOpusFrames(right);
    const std::string bwav = MakeNxOpusBwav(MakeNxOpusStream(left_packets, kSkip),
                                            MakeNxOpusStream(right_packets, kSkip), kSkip,
                                            kSamples);

    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Opus.bwav", bwav);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(), options,
                                         {}, nullptr, &summary, &error) ==
            FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);
    REQUIRE(summary.files_failed == 0);

    const auto expected_left = DecodeOpusFrames(left_packets, kSkip, kSamples);
    const auto expected_right = DecodeOpusFrames(right_packets, kSkip, kSamples);
    const auto wav = WavOf(out_dir.path / "Music", "Opus");
    REQUIRE(wav.substr(44, 2 * kSamples * 2) ==
            PcmPayload(Interleave(expected_left, expected_right)));
}

TEST_CASE("FileSys::Music rejects hostile BWAV headers without wild allocations",
          "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));

    std::string wrap_stream(0x2C, '\0');
    Put32(wrap_stream, 0x00, 0x80000001);
    wrap_stream[0x09] = 1;
    Put32(wrap_stream, 0x0c, 48000);
    Put32(wrap_stream, 0x10, 0xFFFFFFF0);
    Put(stream / "BGM_Wrap.bwav", MakeNxOpusBwav(wrap_stream, wrap_stream, 0, 28));

    std::string huge = MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28));
    Put32(huge, 0x10 + 0x0c, 0x20000000);
    Put(stream / "BGM_Huge.bwav", huge);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(), options,
                                         {}, nullptr, &summary, &error) ==
            FileSys::Music::Result::IoError);
    REQUIRE(summary.files_ok == 0);
    REQUIRE(summary.files_failed == 2);
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Wrap.bwav,Music/Wrap.wav,bgm,,,") != std::string::npos);
    REQUIRE(manifest.find("NXOpus: missing data info chunk") != std::string::npos);
    REQUIRE(manifest.find("declared sample count exceeds the stream data") != std::string::npos);
}

TEST_CASE("FileSys::Music embeds a chosen cover into every track", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Cover.bwav", MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Wav;
    options.cover_override.assign(kPng.begin(), kPng.end());

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(), options,
                                         {}, nullptr, &summary, &error) ==
            FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);

    const auto wav = WavOf(out_dir.path / "Music", "Cover");
    REQUIRE(wav.find("APIC") != std::string::npos);
    REQUIRE(wav.find("image/png") != std::string::npos);
    const std::string png(reinterpret_cast<const char*>(kPng.data()), kPng.size());
    REQUIRE(wav.find(png) != std::string::npos);
    REQUIRE(wav.find("TIT2") != std::string::npos);
    REQUIRE(wav.find("Cover") != std::string::npos);
}

TEST_CASE("FileSys::Music extracts only the selected kinds", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Main.bwav", MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));
    Put(stream / "BGM_Scene_Intro.bwav",
        MakeDspBwav(NibblePattern(2, 28), NibblePattern(10, 28)));
    Put(stream / "BGM_Amb_Close_X.bwav",
        MakeDspBwav(NibblePattern(3, 28), NibblePattern(11, 28)));
    Put(stream / "Dm_Cut_Scene.bwav",
        MakeDspBwav(NibblePattern(4, 28), NibblePattern(12, 28)));
    Put(stream / "Dm_Title_0005.bwav",
        MakeDspBwav(NibblePattern(5, 28), NibblePattern(13, 28)));
    const fs::path main = dump_dir.path / "base/exefs/main";

    FileSys::Music::SourceInfo info;
    REQUIRE(FileSys::Music::ScanMusic(main.string(), info));
    REQUIRE(info.stream_count == 5);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Bgm)] == 1);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Cutscene)] == 1);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Title)] == 1);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Segments)] == 1);
    REQUIRE(info.kind_counts[static_cast<std::size_t>(FileSys::Music::Kind::Stems)] == 1);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.kinds = {true, true, false, false, false};

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 2);
    REQUIRE(fs::exists(out_dir.path / "Music/Main.wav"));
    REQUIRE(fs::exists(out_dir.path / "Cutscenes/Cut/Scene.wav"));
    REQUIRE(!fs::exists(out_dir.path / "Segments/Scene/Intro.wav"));
    REQUIRE(!fs::exists(out_dir.path / "Stems/Amb/Close X.wav"));
    REQUIRE(!fs::exists(out_dir.path / "Title/Title.wav"));
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("BGM_Main.bwav,Music/Main.wav,bgm,") != std::string::npos);
    REQUIRE(manifest.find("Dm_Cut_Scene.bwav,Cutscenes/Cut/Scene.wav,cutscene,") !=
            std::string::npos);
    REQUIRE(manifest.find("BGM_Scene_Intro") == std::string::npos);
    REQUIRE(manifest.find("BGM_Amb_Close") == std::string::npos);
    REQUIRE(manifest.find("Dm_Title") == std::string::npos);

    options.kinds = {false, false, false, false, false};
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::NoMusic);
    REQUIRE(error.find("kinds") != std::string::npos);
}

TEST_CASE("FileSys::Music writes Ogg Opus files", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path main = MakeDump(dump_dir.path);

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Opus;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic(main.string(), options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 4);
    REQUIRE(fs::exists(out_dir.path / "Music/Main.opus"));
    REQUIRE(fs::exists(out_dir.path / "Music/New.opus"));
    REQUIRE(fs::exists(out_dir.path / "Title/Title.opus"));
    REQUIRE(!fs::exists(out_dir.path / "Music/Main.wav"));
    const auto manifest = ReadAll(out_dir.path / "manifest.csv");
    REQUIRE(manifest.find("Music/Main.opus") != std::string::npos);

    const auto main_pages = ParseOgg(ReadAll(out_dir.path / "Music/Main.opus"));
    const auto new_pages = ParseOgg(ReadAll(out_dir.path / "Music/New.opus"));
    REQUIRE(main_pages.size() == 3);
    REQUIRE((main_pages[0].flags & 0x02) != 0);
    REQUIRE(main_pages[0].granule == 0);
    REQUIRE(main_pages[0].packets.size() == 1);
    const auto& head = main_pages[0].packets[0];
    REQUIRE(std::memcmp(head.data(), "OpusHead", 8) == 0);
    REQUIRE(head[8] == 1);
    REQUIRE(head[9] == 2);
    u16 preskip{};
    std::memcpy(&preskip, head.data() + 10, sizeof(preskip));
    REQUIRE(preskip > 0);
    u32 input_rate{};
    std::memcpy(&input_rate, head.data() + 12, sizeof(input_rate));
    REQUIRE(input_rate == 32000);
    REQUIRE(head[18] == 0);

    const auto& tags = main_pages[1].packets[0];
    REQUIRE(main_pages[1].granule == 0);
    REQUIRE(std::memcmp(tags.data(), "OpusTags", 8) == 0);
    const std::string tags_bytes(reinterpret_cast<const char*>(tags.data()), tags.size());
    REQUIRE(tags_bytes.find("TITLE=Main") != std::string::npos);
    REQUIRE(tags_bytes.find("ALBUM=") != std::string::npos);

    REQUIRE((main_pages[2].flags & 0x04) != 0);
    REQUIRE(main_pages[2].packets.size() == 1);
    REQUIRE(main_pages[2].granule == preskip + 42);
    int opus_error = OPUS_OK;
    std::unique_ptr<OpusDecoder, decltype(&opus_decoder_destroy)> decoder{
        opus_decoder_create(48000, 2, &opus_error), &opus_decoder_destroy};
    REQUIRE(decoder != nullptr);
    REQUIRE(opus_error == OPUS_OK);
    std::array<s16, 5760 * 2> decoded{};
    REQUIRE(opus_decode(decoder.get(), main_pages[2].packets[0].data(),
                        static_cast<opus_int32>(main_pages[2].packets[0].size()),
                        decoded.data(), 5760, 0) == 960);

    const auto& new_head = new_pages[0].packets[0];
    u32 new_rate{};
    std::memcpy(&new_rate, new_head.data() + 12, sizeof(new_rate));
    REQUIRE(new_rate == 48000);
    u16 new_preskip{};
    std::memcpy(&new_preskip, new_head.data() + 10, sizeof(new_preskip));
    REQUIRE(new_pages.back().granule == new_preskip + 28);
}

TEST_CASE("FileSys::Music embeds the cover into the Opus tags", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Cover.bwav", MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Opus;
    options.cover_override.assign(kPng.begin(), kPng.end());

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(),
                                         options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);

    const auto pages = ParseOgg(ReadAll(out_dir.path / "Music/Cover.opus"));
    const auto& tags = pages[1].packets[0];
    const std::string tags_bytes(reinterpret_cast<const char*>(tags.data()), tags.size());
    const auto marker = tags_bytes.find("METADATA_BLOCK_PICTURE=");
    REQUIRE(marker != std::string::npos);
    const std::string picture = Base64Decode(
        std::string_view{tags_bytes}.substr(marker + sizeof("METADATA_BLOCK_PICTURE=") - 1));
    REQUIRE(picture.find("image/png") != std::string::npos);
    const std::string png(reinterpret_cast<const char*>(kPng.data()), kPng.size());
    REQUIRE(picture.find(png) != std::string::npos);
    REQUIRE(tags_bytes.find("TITLE=Cover") != std::string::npos);
}

TEST_CASE("FileSys::Music spans a large cover's Opus tags across pages", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Cover.bwav", MakeDspBwav(NibblePattern(1, 28), NibblePattern(9, 28)));

    std::vector<u8> big_cover(kPng.begin(), kPng.end());
    big_cover.resize(90 * 1024, 'A');

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Opus;
    options.cover_override = big_cover;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(),
                                         options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);

    const auto pages = ParseOgg(ReadAll(out_dir.path / "Music/Cover.opus"));
    REQUIRE(pages.size() > 3);
    const std::vector<u8>* tags = nullptr;
    for (const auto& page : pages) {
        for (const auto& packet : page.packets) {
            if (packet.size() >= 8 && std::memcmp(packet.data(), "OpusTags", 8) == 0) {
                tags = &packet;
            }
        }
    }
    REQUIRE(tags != nullptr);
    REQUIRE(tags->size() > 65025 + 8);

    const std::string tags_bytes(reinterpret_cast<const char*>(tags->data()), tags->size());
    const auto marker = tags_bytes.find("METADATA_BLOCK_PICTURE=");
    REQUIRE(marker != std::string::npos);
    const std::string picture = Base64Decode(
        std::string_view{tags_bytes}.substr(marker + sizeof("METADATA_BLOCK_PICTURE=") - 1));
    REQUIRE(picture.find("image/png") != std::string::npos);
    REQUIRE(picture.find(std::string(big_cover.begin(), big_cover.end())) !=
            std::string::npos);
    REQUIRE(std::memcmp(pages[0].packets[0].data(), "OpusHead", 8) == 0);
    REQUIRE((pages.back().flags & 0x04) != 0);
}

namespace {

std::string MakeQuadBwav(const std::vector<s16>& left, const std::vector<s16>& far_left,
                         const std::vector<s16>& far_right, const std::vector<s16>& right) {
    REQUIRE(left.size() == 28);
    REQUIRE(far_left.size() == 28);
    REQUIRE(far_right.size() == 28);
    REQUIRE(right.size() == 28);
    constexpr u32 kInterleave = 2 * 8;
    constexpr u32 kDataStart = 0x10 + 4 * 0x4C;
    std::string out(kDataStart + 2 * 4 * kInterleave, '\0');
    std::memcpy(out.data(), "BWAV", 4);
    Put16(out, 0x04, 0xFEFF);
    Put16(out, 0x06, 0x0001);
    Put16(out, 0x0e, 4);
    for (u16 ch = 0; ch < 4; ++ch) {
        const std::size_t base = 0x10 + 0x4C * ch;
        const u32 own_start = kDataStart + ch * kInterleave;
        Put16(out, base + 0x00, 1);
        Put32(out, base + 0x04, 48000);
        Put32(out, base + 0x0c, 28);
        Put32(out, base + 0x30, own_start);
        Put32(out, base + 0x34, own_start);
        Put32(out, base + 0x38, 1);
        Put32(out, base + 0x3c, -1);
    }
    Put32(out, 0x8C, kDataStart + kInterleave);
    const std::array<const std::vector<s16>*, 4> channels{&left, &far_left, &far_right, &right};
    for (u32 frame = 0; frame < 2; ++frame) {
        for (u16 ch = 0; ch < 4; ++ch) {
            const std::vector<s16>& samples = *channels[ch];
            std::size_t at = kDataStart + frame * 4 * kInterleave + ch * kInterleave;
            out[at++] = '\x00';
            for (u32 pair = 0; pair < 7; ++pair) {
                const s16 high = samples[frame * 14 + pair * 2];
                const s16 low = samples[frame * 14 + pair * 2 + 1];
                out[at++] = static_cast<char>((NibbleOf(high) << 4) | NibbleOf(low));
            }
        }
    }
    return out;
}

}

TEST_CASE("FileSys::Music writes multichannel Opus with a family 1 head", "[core][music]") {
    TempDir dump_dir;
    TempDir out_dir;
    const fs::path stream = dump_dir.path / "base/romfs/Sound/Resource/Stream";
    Put(dump_dir.path / "base/exefs/main", "main");
    Put(dump_dir.path / "base/exefs/main.npdm", Npdm(TitleId));
    Put(stream / "BGM_Quad.bwav",
        MakeQuadBwav(NibblePattern(1, 28), NibblePattern(5, 28), NibblePattern(9, 28),
                     NibblePattern(13, 28)));

    FileSys::Music::Options options;
    options.out_dir = out_dir.path;
    options.layout = FileSys::Music::Layout::ByKind;
    options.encoding = FileSys::Music::Encoding::Opus;

    FileSys::Music::Summary summary;
    std::string error;
    REQUIRE(FileSys::Music::ExtractMusic((dump_dir.path / "base/exefs/main").string(),
                                         options, {}, nullptr, &summary,
                                         &error) == FileSys::Music::Result::Success);
    REQUIRE(summary.files_ok == 1);

    const auto pages = ParseOgg(ReadAll(out_dir.path / "Music/Quad.opus"));
    const auto& head = pages[0].packets[0];
    REQUIRE(std::memcmp(head.data(), "OpusHead", 8) == 0);
    REQUIRE(head[8] == 1);
    REQUIRE(head[9] == 4);
    REQUIRE(head[18] == 1);
    REQUIRE(head[19] == 4);
    REQUIRE(head[20] == 0);
    REQUIRE(head.size() == 21 + 4);
    REQUIRE(head[21] == 0);
    REQUIRE(head[22] == 1);
    REQUIRE(head[23] == 2);
    REQUIRE(head[24] == 3);
    u16 preskip{};
    std::memcpy(&preskip, head.data() + 10, sizeof(preskip));
    REQUIRE(pages.back().granule == preskip + 28);

    int opus_error = OPUS_OK;
    const std::array<unsigned char, 4> decode_mapping{0, 1, 2, 3};
    using MsDecoderPtr = std::unique_ptr<OpusMSDecoder, void (*)(OpusMSDecoder*)>;
    MsDecoderPtr decoder{opus_multistream_decoder_create(48000, 4, 4, 0,
                                                         decode_mapping.data(), &opus_error),
                         &opus_multistream_decoder_destroy};
    REQUIRE(decoder != nullptr);
    REQUIRE(opus_error == OPUS_OK);
    const auto& packet = pages.back().packets.back();
    std::array<s16, 5760 * 4> decoded{};
    REQUIRE(opus_multistream_decode(decoder.get(), packet.data(),
                                    static_cast<opus_int32>(packet.size()), decoded.data(),
                                    5760, 0) == 960);
}
