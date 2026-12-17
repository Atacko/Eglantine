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

/// Four-character section tag, e.g. MakeTag("PMEM"). Stored little-endian.
[[nodiscard]] constexpr u32 MakeTag(std::string_view s) {
    return u32(u8(s[0])) | (u32(u8(s[1])) << 8) | (u32(u8(s[2])) << 16) | (u32(u8(s[3])) << 24);
}

[[nodiscard]] std::string TagToString(u32 tag);

/**
 * Binary archive for save states, in the style of PPSSPP's PointerWrap: the same Do() calls
 * write or read depending on the mode, so one function describes both directions.
 *
 * The body is a sequence of sections: [tag u32][version u32][size u64][payload]. A section
 * reader learns the stored version and branches on it, so a subsystem can add fields without
 * invalidating older states. Errors never throw (common builds with -fno-exceptions): the first
 * failure is recorded, every later Do() becomes a no-op, and the caller checks Ok().
 */
class Archive {
public:
    enum class Mode : u8 { Write, Read };

    /// Archive that appends to an internal buffer.
    [[nodiscard]] static Archive ForWrite();
    /// Archive that reads from `data`, which must outlive the archive.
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
    /// Records the first error; later ones are dropped.
    void Fail(std::string message);

    /// Read position, or the written size.
    [[nodiscard]] size_t Position() const {
        return IsReading() ? read_pos : buffer.size();
    }
    [[nodiscard]] size_t Remaining() const {
        return IsReading() ? read_data.size() - read_pos : 0;
    }

    /// The written bytes. Valid once every section is closed.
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

    /// Writes `data` (write mode only). Pair with ReadSpan on the read side for large blobs that
    /// should not be copied twice.
    void WriteSpan(std::span<const u8> data);
    /// Returns a view of the next `size` bytes of the input and skips them (read mode only).
    [[nodiscard]] std::span<const u8> ReadSpan(size_t size);

    /**
     * Opens a section. Writing: emits the header with `current_version`; returns it. Reading:
     * reads the next header; returns the stored version, or 0 (and fails) when the tag differs or
     * the version is outside [min_version, current_version].
     */
    u32 BeginSection(u32 tag, u32 min_version, u32 current_version);
    /// Closes the innermost section. Reading: skips payload a newer writer appended; fails on
    /// overrun.
    void EndSection();

    /// Reading: the tag of the next section without consuming it, or nullopt at the end.
    [[nodiscard]] std::optional<u32> PeekSectionTag() const;
    /// Reading: skips the next section whole.
    void SkipSection();

private:
    explicit Archive(Mode mode_) : mode{mode_} {}

    struct OpenSection {
        u32 tag;
        size_t start; ///< Offset of the payload.
        u64 size;     ///< Payload size (read mode).
    };

    Mode mode;
    std::vector<u8> buffer;
    std::span<const u8> read_data;
    size_t read_pos = 0;
    std::vector<OpenSection> open_sections;
    std::string error;
};

/// RAII helper: `if (SectionScope s{ar, tag, 1, 2}) { ... s.Version() ... }`.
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

/// Fixed header at the start of a save-state file. The body after it is zstd-compressed.
struct FileHeader {
    static constexpr std::array<char, 4> Magic{'E', 'G', 'S', 'S'};
    static constexpr u32 CurrentFormatVersion = 1;
    /// The body after the header is one zstd frame; otherwise it is stored as is (sections that
    /// hold bulk data, such as guest memory, compress themselves).
    static constexpr u32 FlagBodyCompressed = 1u << 0;
    /// code_aslr_offset is set: a fresh boot must load the code at the same offset.
    static constexpr u32 FlagHasCodeAslrOffset = 1u << 1;

    std::array<char, 4> magic = Magic;
    u32 format_version = CurrentFormatVersion;
    u32 header_size = sizeof(FileHeader);
    u32 flags = 0;
    u64 program_id = 0;
    u64 created_unix_seconds = 0;
    u64 body_size = 0; ///< Uncompressed body size.
    std::array<char, 48> build_revision{}; ///< Git revision of the writing build.
    std::array<char, 64> build_version{};
    u64 code_aslr_offset = 0; ///< Loader ASLR offset of the code (FlagHasCodeAslrOffset).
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

// Largest save-state body size accepted when reading a file.
inline constexpr u64 MaxBodySize = u64{16} << 30;

[[nodiscard]] std::string_view FileCheckToString(FileCheck check);

/// Checks the fixed header fields (magic, format, header size, optional build revision).
[[nodiscard]] FileCheck CheckFileHeader(const FileHeader& header,
                                        std::string_view required_revision);

/// Prefixes `header` to `body`, zstd-compressing the body when `compress` is set. Fills in the
/// size, format and flag fields of the header.
[[nodiscard]] std::vector<u8> PackFile(FileHeader header, std::span<const u8> body, bool compress);

/// Parses a packed file. When `required_revision` is not empty, the stored build revision must
/// match it: save states are tied to the build that wrote them (see notes on versioning).
[[nodiscard]] FileCheck UnpackFile(std::span<const u8> file, std::string_view required_revision,
                                   FileHeader& out_header, std::vector<u8>& out_body);

/// Like UnpackFile, without copying an uncompressed body: `out_body` then points into `file`
/// (keep `file` alive). A compressed body is decompressed into `storage`. States are 1-2 GB, so
/// the copy would double the memory a load needs.
[[nodiscard]] FileCheck UnpackFileView(std::span<const u8> file, std::string_view required_revision,
                                       FileHeader& out_header, std::vector<u8>& storage,
                                       std::span<const u8>& out_body);

/// Copies `src` into a fixed char array, truncating, always NUL-terminated.
template <size_t N>
void CopyString(std::array<char, N>& dst, std::string_view src) {
    dst.fill('\0');
    std::memcpy(dst.data(), src.data(), src.size() < N - 1 ? src.size() : N - 1);
}

template <size_t N>
[[nodiscard]] std::string_view ViewString(const std::array<char, N>& src) {
    return std::string_view{src.data(), strnlen(src.data(), N)};
}

} // namespace Common::SaveState
