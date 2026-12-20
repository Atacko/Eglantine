// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <concepts>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "common/common_types.h"

namespace Common::SaveState {

[[nodiscard]] constexpr u32 MakeTag(std::string_view s) {
    return u32(u8(s[0])) | (u32(u8(s[1])) << 8) | (u32(u8(s[2])) << 16) | (u32(u8(s[3])) << 24);
}

[[nodiscard]] std::string TagToString(u32 tag);

class Archive {
public:
    enum class Mode : u8 { Write, Read };

    [[nodiscard]] static Archive ForWrite();
    [[nodiscard]] static Archive ForRead(std::span<const u8> data);

    [[nodiscard]] Mode GetMode() const {
        return mode;
    }
    [[nodiscard]] bool IsReading() const {
        return mode == Mode::Read;
    }
    [[nodiscard]] bool IsWriting() const {
        return mode == Mode::Write;
    }
    [[nodiscard]] bool Ok() const {
        return error.empty();
    }
    [[nodiscard]] const std::string& Error() const {
        return error;
    }
    void Fail(std::string message);

    [[nodiscard]] size_t Position() const {
        return IsReading() ? read_pos : buffer.size();
    }
    [[nodiscard]] size_t Remaining() const {
        return IsReading() ? read_data.size() - read_pos : 0;
    }

    [[nodiscard]] std::vector<u8> TakeBuffer();

    void DoBytes(void* data, size_t size);

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    void Do(T& value) {
        DoBytes(&value, sizeof(T));
    }

    template <typename T>
        requires std::is_trivially_copyable_v<T>
    void Do(std::vector<T>& values) {
        u64 count = values.size();
        Do(count);
        if (IsReading()) {
            if (!Ok() || count > Remaining() / sizeof(T)) {
                Fail("vector length exceeds the remaining data");
                return;
            }
            values.resize(static_cast<size_t>(count));
        }
        DoBytes(values.data(), values.size() * sizeof(T));
    }

    void Do(std::string& value);

    void WriteSpan(std::span<const u8> data);
    [[nodiscard]] std::span<const u8> ReadSpan(size_t size);

    u32 BeginSection(u32 tag, u32 min_version, u32 current_version);
    void EndSection();

    [[nodiscard]] std::optional<u32> PeekSectionTag() const;
    void SkipSection();

private:
    explicit Archive(Mode mode_) : mode{mode_} {}

    struct OpenSection {
        u32 tag;
        size_t start;
        u64 size;
    };

    Mode mode;
    std::vector<u8> buffer;
    std::span<const u8> read_data;
    size_t read_pos = 0;
    std::vector<OpenSection> open_sections;
    std::string error;
};

class SectionScope {
public:
    SectionScope(Archive& ar_, u32 tag, u32 min_version, u32 current_version)
        : ar{ar_}, version{ar_.BeginSection(tag, min_version, current_version)} {}
    ~SectionScope() {
        if (version != 0) {
            ar.EndSection();
        }
    }
    SectionScope(const SectionScope&) = delete;
    SectionScope& operator=(const SectionScope&) = delete;

    [[nodiscard]] u32 Version() const {
        return version;
    }
    explicit operator bool() const {
        return version != 0;
    }

private:
    Archive& ar;
    u32 version;
};

struct FileHeader {
    static constexpr std::array<char, 4> Magic{'E', 'G', 'S', 'S'};
    static constexpr u32 CurrentFormatVersion = 1;
    static constexpr u32 FlagBodyCompressed = 1u << 0;
    static constexpr u32 FlagHasCodeAslrOffset = 1u << 1;

    std::array<char, 4> magic = Magic;
    u32 format_version = CurrentFormatVersion;
    u32 header_size = sizeof(FileHeader);
    u32 flags = 0;
    u64 program_id = 0;
    u64 created_unix_seconds = 0;
    u64 body_size = 0;
    std::array<char, 48> build_revision{};
    std::array<char, 64> build_version{};
    u64 code_aslr_offset = 0;
    std::array<u8, 96> reserved{};
};
static_assert(sizeof(FileHeader) == 256);
static_assert(std::is_trivially_copyable_v<FileHeader>);

enum class FileCheck {
    Ok,
    TooShort,
    BadMagic,
    UnsupportedFormat,
    BuildMismatch,
    Corrupt,
};

inline constexpr u64 MaxBodySize = u64{16} << 30;

[[nodiscard]] std::string_view FileCheckToString(FileCheck check);

[[nodiscard]] FileCheck CheckFileHeader(const FileHeader& header,
                                        std::string_view required_revision);

[[nodiscard]] std::vector<u8> PackFile(FileHeader header, std::span<const u8> body, bool compress);

[[nodiscard]] FileCheck UnpackFile(std::span<const u8> file, std::string_view required_revision,
                                   FileHeader& out_header, std::vector<u8>& out_body);

[[nodiscard]] FileCheck UnpackFileView(std::span<const u8> file, std::string_view required_revision,
                                       FileHeader& out_header, std::vector<u8>& storage,
                                       std::span<const u8>& out_body);

template <size_t N>
void CopyString(std::array<char, N>& dst, std::string_view src) {
    dst.fill('\0');
    std::memcpy(dst.data(), src.data(), src.size() < N - 1 ? src.size() : N - 1);
}

template <size_t N>
[[nodiscard]] std::string_view ViewString(const std::array<char, N>& src) {
    return std::string_view{src.data(), strnlen(src.data(), N)};
}

}
