// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <limits>

#include <fmt/format.h>

#include "common/savestate/archive.h"
#include "common/zstd_compression.h"

namespace Common::SaveState {

namespace {
constexpr size_t SectionHeaderSize = sizeof(u32) + sizeof(u32) + sizeof(u64);
constexpr int FileCompressionLevel = 3;
} // namespace

std::string TagToString(u32 tag) {
    std::string out(4, '?');
    for (size_t i = 0; i < 4; ++i) {
        const char c = static_cast<char>((tag >> (i * 8)) & 0xFF);
        if (c >= 0x20 && c < 0x7F) {
            out[i] = c;
        }
    }
    return out;
}

Archive Archive::ForWrite() {
    return Archive{Mode::Write};
}

Archive Archive::ForRead(std::span<const u8> data) {
    Archive ar{Mode::Read};
    ar.read_data = data;
    return ar;
}

void Archive::Fail(std::string message) {
    if (error.empty()) {
        error = message.empty() ? std::string{"unknown error"} : std::move(message);
    }
}

std::vector<u8> Archive::TakeBuffer() {
    if (!open_sections.empty()) {
        Fail("buffer taken with open sections");
    }
    return std::move(buffer);
}

void Archive::DoBytes(void* data, size_t size) {
    if (!Ok() || size == 0) {
        return;
    }
    if (IsWriting()) {
        const auto* bytes = static_cast<const u8*>(data);
        buffer.insert(buffer.end(), bytes, bytes + size);
        return;
    }
    if (size > Remaining()) {
        Fail(fmt::format("read of {} bytes past the end at offset {}", size, read_pos));
        return;
    }
    std::memcpy(data, read_data.data() + read_pos, size);
    read_pos += size;
}

void Archive::Do(std::string& value) {
    u64 length = value.size();
    Do(length);
    if (IsReading()) {
        if (!Ok() || length > Remaining()) {
            Fail("string length exceeds the remaining data");
            return;
        }
        value.resize(static_cast<size_t>(length));
    }
    DoBytes(value.data(), value.size());
}

void Archive::WriteSpan(std::span<const u8> data) {
    if (!IsWriting()) {
        Fail("WriteSpan on a reading archive");
        return;
    }
    if (Ok()) {
        buffer.insert(buffer.end(), data.begin(), data.end());
    }
}

std::span<const u8> Archive::ReadSpan(size_t size) {
    if (!IsReading()) {
        Fail("ReadSpan on a writing archive");
        return {};
    }
    if (!Ok()) {
        return {};
    }
    if (size > Remaining()) {
        Fail(fmt::format("span of {} bytes past the end at offset {}", size, read_pos));
        return {};
    }
    const auto out = read_data.subspan(read_pos, size);
    read_pos += size;
    return out;
}

u32 Archive::BeginSection(u32 tag, u32 min_version, u32 current_version) {
    if (!Ok()) {
        return 0;
    }
    if (IsWriting()) {
        u32 version = current_version;
        u64 size = 0; // patched by EndSection
        Do(tag);
        Do(version);
        Do(size);
        open_sections.push_back({tag, buffer.size(), 0});
        return current_version;
    }

    u32 stored_tag = 0;
    u32 version = 0;
    u64 size = 0;
    Do(stored_tag);
    Do(version);
    Do(size);
    if (!Ok()) {
        return 0;
    }
    if (stored_tag != tag) {
        Fail(fmt::format("expected section {}, found {}", TagToString(tag),
                         TagToString(stored_tag)));
        return 0;
    }
    if (version < min_version || version > current_version) {
        Fail(fmt::format("section {} version {} outside supported {}..{}", TagToString(tag),
                         version, min_version, current_version));
        return 0;
    }
    if (size > Remaining()) {
        Fail(fmt::format("section {} size {} exceeds the remaining data", TagToString(tag), size));
        return 0;
    }
    open_sections.push_back({tag, read_pos, size});
    return version;
}

void Archive::EndSection() {
    if (open_sections.empty()) {
        Fail("EndSection without a section");
        return;
    }
    const OpenSection section = open_sections.back();
    open_sections.pop_back();
    if (!Ok()) {
        return;
    }
    if (IsWriting()) {
        const u64 size = buffer.size() - section.start;
        std::memcpy(buffer.data() + section.start - sizeof(u64), &size, sizeof(size));
        return;
    }
    const size_t end = section.start + static_cast<size_t>(section.size);
    if (read_pos > end) {
        Fail(fmt::format("section {} overrun by {} bytes", TagToString(section.tag),
                         read_pos - end));
        return;
    }
    read_pos = end;
}

std::optional<u32> Archive::PeekSectionTag() const {
    if (!IsReading() || !Ok() || Remaining() < SectionHeaderSize) {
        return std::nullopt;
    }
    u32 tag = 0;
    std::memcpy(&tag, read_data.data() + read_pos, sizeof(tag));
    return tag;
}

void Archive::SkipSection() {
    if (!IsReading() || !Ok()) {
        return;
    }
    if (Remaining() < SectionHeaderSize) {
        Fail("no section to skip");
        return;
    }
    u64 size = 0;
    std::memcpy(&size, read_data.data() + read_pos + 2 * sizeof(u32), sizeof(size));
    if (size > Remaining() - SectionHeaderSize) {
        Fail("skipped section exceeds the remaining data");
        return;
    }
    read_pos += SectionHeaderSize + static_cast<size_t>(size);
}

std::string_view FileCheckToString(FileCheck check) {
    switch (check) {
    case FileCheck::Ok:
        return "ok";
    case FileCheck::TooShort:
        return "file too short";
    case FileCheck::BadMagic:
        return "not a save state";
    case FileCheck::UnsupportedFormat:
        return "unsupported save state format";
    case FileCheck::BuildMismatch:
        return "save state was written by a different build";
    case FileCheck::Corrupt:
        return "save state is corrupt";
    }
    return "unknown";
}

std::vector<u8> PackFile(FileHeader header, std::span<const u8> body, bool compress) {
    header.magic = FileHeader::Magic;
    header.format_version = FileHeader::CurrentFormatVersion;
    header.header_size = sizeof(FileHeader);
    header.body_size = body.size();
    header.flags = compress ? (header.flags | FileHeader::FlagBodyCompressed)
                            : (header.flags & ~FileHeader::FlagBodyCompressed);

    std::vector<u8> compressed;
    std::span<const u8> payload = body;
    if (compress) {
        compressed = Compression::CompressDataZSTD(body.data(), body.size(), FileCompressionLevel);
        payload = compressed;
    }
    std::vector<u8> out(sizeof(FileHeader) + payload.size());
    std::memcpy(out.data(), &header, sizeof(FileHeader));
    if (!payload.empty()) {
        std::memcpy(out.data() + sizeof(FileHeader), payload.data(), payload.size());
    }
    return out;
}

FileCheck UnpackFile(std::span<const u8> file, std::string_view required_revision,
                     FileHeader& out_header, std::vector<u8>& out_body) {
    std::vector<u8> storage;
    std::span<const u8> view;
    const FileCheck check = UnpackFileView(file, required_revision, out_header, storage, view);
    if (check != FileCheck::Ok) {
        out_body.clear();
        return check;
    }
    if (!storage.empty() || view.empty()) {
        out_body = std::move(storage);
    } else {
        out_body.assign(view.begin(), view.end());
    }
    return FileCheck::Ok;
}

FileCheck CheckFileHeader(const FileHeader& header, std::string_view required_revision) {
    if (header.magic != FileHeader::Magic) {
        return FileCheck::BadMagic;
    }
    if (header.format_version != FileHeader::CurrentFormatVersion ||
        header.header_size != sizeof(FileHeader)) {
        return FileCheck::UnsupportedFormat;
    }
    if (!required_revision.empty() && ViewString(header.build_revision) != required_revision) {
        return FileCheck::BuildMismatch;
    }
    return FileCheck::Ok;
}

FileCheck UnpackFileView(std::span<const u8> file, std::string_view required_revision,
                         FileHeader& out_header, std::vector<u8>& storage,
                         std::span<const u8>& out_body) {
    storage.clear();
    out_body = {};
    if (file.size() < sizeof(FileHeader)) {
        return FileCheck::TooShort;
    }
    std::memcpy(&out_header, file.data(), sizeof(FileHeader));
    if (const FileCheck header_check = CheckFileHeader(out_header, required_revision);
        header_check != FileCheck::Ok) {
        return header_check;
    }
    const auto payload = file.subspan(sizeof(FileHeader));
    if ((out_header.flags & FileHeader::FlagBodyCompressed) == 0) {
        if (payload.size() != out_header.body_size) {
            return FileCheck::Corrupt;
        }
        out_body = payload;
        return FileCheck::Ok;
    }
    if (out_header.body_size > MaxBodySize ||
        out_header.body_size > std::numeric_limits<size_t>::max()) {
        return FileCheck::Corrupt;
    }
    // Validate the zstd frame's declared content size before allocating storage.
    auto decompressed =
        Compression::TryDecompressDataZSTD(payload, static_cast<size_t>(out_header.body_size));
    if (!decompressed || decompressed->size() != out_header.body_size) {
        return FileCheck::Corrupt;
    }
    storage = std::move(*decompressed);
    out_body = storage;
    return FileCheck::Ok;
}

} // namespace Common::SaveState
