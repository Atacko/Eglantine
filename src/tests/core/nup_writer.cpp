// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include <fmt/format.h>
#include <openssl/evp.h>

#include "common/fs/fs_util.h"
#include "common/scope_exit.h"
#include "core/core.h"
#include "core/file_sys/nup_container.h"
#include "core/file_sys/nup_writer.h"
#include "core/file_sys/control_metadata.h"
#include "core/file_sys/nca_metadata.h"
#include "core/file_sys/registered_cache.h"
#include "core/file_sys/romfs.h"
#include "core/file_sys/romfs_factory.h"
#include "core/file_sys/system_archive/system_archive.h"
#include "core/file_sys/vfs/vfs_real.h"
#include "core/file_sys/vfs/vfs_vector.h"
#include "core/loader/nup.h"

namespace {

namespace fs = std::filesystem;
using FileSys::NupContainer;

struct TempDir {
    fs::path path = fs::temp_directory_path() /
                    ("nup-test-" +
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

std::string Read(const FileSys::VirtualFile& f) {
    std::string out(f->GetSize(), '\0');
    f->Read(reinterpret_cast<u8*>(out.data()), out.size(), 0);
    return out;
}

// Enough of an NPDM for the packer: the program ID at ACI0 + 0x10.
std::string Npdm(u64 program_id) {
    std::string npdm(0x100, '\0');
    npdm.replace(0x80, 4, "ACI0");
    for (int i = 0; i < 8; ++i) {
        npdm[0x90 + i] = static_cast<char>(program_id >> (8 * i));
    }
    return npdm;
}

std::array<u8, 32> Sha256(std::string_view data) {
    std::array<u8, 32> out{};
    unsigned int length{};
    EVP_Digest(data.data(), data.size(), out.data(), &length, EVP_sha256(), nullptr);
    return out;
}

u64 Le(const std::string& buf, size_t at, size_t bytes) {
    u64 value = 0;
    for (size_t i = 0; i < bytes; ++i) {
        value |= static_cast<u64>(static_cast<u8>(buf[at + i])) << (8 * i);
    }
    return value;
}

struct RawFile {
    std::string name;
    u64 size;
    std::array<u8, 32> sha256;
    u64 extent_offset;
    u64 extent_size;
    u8 codec;
};

// Reads the file records straight from the TOC, which NupContainer does not expose.
std::vector<RawFile> RawFiles(const std::string& nup) {
    const u64 toc = Le(nup, 0x08, 8);
    const u64 packages = Le(nup, toc + 0x04, 4);
    const u64 dirs = Le(nup, toc + 0x08, 8);
    const u64 files = Le(nup, toc + 0x10, 8);
    const u64 pool = toc + Le(nup, toc + 0x18, 8);
    std::vector<RawFile> out;
    u64 pos = toc + 0x30 + packages * 0x40 + dirs * 0x18;
    for (u64 i = 0; i < files; ++i, pos += 0x50) {
        RawFile file{nup.substr(pool + Le(nup, pos, 4), Le(nup, pos + 4, 4)),
                     Le(nup, pos + 0x08, 8),
                     {},
                     Le(nup, pos + 0x10, 8),
                     Le(nup, pos + 0x18, 8),
                     static_cast<u8>(nup[pos + 0x40])};
        std::copy_n(nup.begin() + static_cast<std::ptrdiff_t>(pos + 0x20), 32,
                    file.sha256.begin());
        out.push_back(file);
    }
    return out;
}

// Every file under `dir` with its contents, keyed by its path relative to `dir`.
std::map<std::string, std::string> SourceTree(const fs::path& dir) {
    std::map<std::string, std::string> out;
    for (const auto& entry : fs::recursive_directory_iterator(dir)) {
        if (entry.is_regular_file() && entry.path().filename() != ".listing") {
            out[fs::relative(entry.path(), dir).generic_string()] = ReadAll(entry.path());
        }
    }
    return out;
}

void PackedTree(const FileSys::VirtualDir& dir, const std::string& prefix,
                std::map<std::string, std::string>& out) {
    if (dir == nullptr) {
        return;
    }
    for (const auto& file : dir->GetFiles()) {
        out[prefix + file->GetName()] = Read(file);
    }
    for (const auto& sub : dir->GetSubdirectories()) {
        PackedTree(sub, prefix + sub->GetName() + "/", out);
    }
}

std::map<std::string, std::string> PackedTree(const FileSys::VirtualDir& dir) {
    std::map<std::string, std::string> out;
    PackedTree(dir, "", out);
    return out;
}

constexpr u64 TitleId = 0x0400ABCD00010000ULL;

void MakeDump(const fs::path& root) {
    Put(root / "Base/ExeFS/main", "base main");
    Put(root / "Base/ExeFS/main.npdm", Npdm(TitleId));
    Put(root / "Base/RomFS/shared.bin", std::string(5000, 's'));
    Put(root / "Base/RomFS/copy/shared.bin", std::string(5000, 's'));
    Put(root / "Base/RomFS/empty", "");
    Put(root / "Base/RomFS/.listing", "listing");
    Put(root / "Base/RomFS/System/Resource/ResourceSizeTable.Product.100.rsizetable", "rst");
    Put(root / "Base/RomFS/big.bin", std::string(64 * 1024, 'b'));
    Put(root / "Base/RomFS/random.bin", [] {
        std::string data(3000, '\0');
        u32 x = 12345;
        for (auto& c : data) {
            x = x * 1664525 + 1013904223;
            c = static_cast<char>(x >> 24);
        }
        return data;
    }());
    Put(root / "updates/65536/exefs/main", "update main");
    Put(root / "updates/65536/exefs/main.npdm", Npdm(TitleId));
    Put(root / "updates/65536/romfs/shared.bin", std::string(5000, 's'));
    Put(root / "updates/65536/romfs/System/Resource/ResourceSizeTable.Product.110.rsizetable",
        "rst");
    Put(root / "updates/65536/romfs/Zeta/a", "a");
    Put(root / "updates/65536/romfs/alpha", "alpha");
    Put(root / "updates/131072/exefs/main", "update 2 main");
    Put(root / "updates/131072/exefs/main.npdm", Npdm(TitleId));
    Put(root / "dlc/0400ABCD00011001/0/romfs/addon.bin", "addon data");
}

void SetLe(std::string& buf, size_t at, u64 value, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) {
        buf[at + i] = static_cast<char>(value >> (8 * i));
    }
}

// Applies `patch` to a valid archive, fixes up the TOC hash and opens the result.
template <typename Patch>
Loader::ResultStatus StatusAfterPatch(std::string nup, Patch&& patch) {
    const u64 toc = Le(nup, 0x08, 8);
    patch(nup, toc);
    const auto hash = Sha256(std::string_view{nup}.substr(toc, Le(nup, 0x10, 8)));
    std::copy(hash.begin(), hash.end(), nup.begin() + 0x18);
    const auto data = std::vector<u8>(nup.begin(), nup.end());
    return NupContainer{std::make_shared<FileSys::VectorVfsFile>(data, "bad.nup")}.GetStatus();
}

} // namespace

TEST_CASE("NUP packs base, updates and add-ons and reads back through NupContainer", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options{.raw_threshold = 16 * 1024};
    std::string error;
    REQUIRE(FileSys::Nup::PackDump(root, archive, options, {}, nullptr, &error) ==
            FileSys::Nup::PackResult::Success);
    INFO(error);
    REQUIRE_FALSE(fs::exists(archive.string() + ".part"));

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);

    const auto& packages = nup.GetPackages();
    REQUIRE(packages.size() == 4);
    REQUIRE(packages[0].kind == NupContainer::PackageKind::Base);
    REQUIRE(packages[0].title_id == TitleId);
    REQUIRE(packages[0].version == 0);
    REQUIRE(packages[0].display_version == "1.0.0");
    REQUIRE(packages[0].npdm.size() == 0x100);
    REQUIRE(packages[1].kind == NupContainer::PackageKind::Update);
    REQUIRE(packages[1].version == 65536);
    REQUIRE(packages[1].display_version == "1.1.0");
    REQUIRE(packages[1].title_id == TitleId);
    REQUIRE_FALSE(packages[1].standalone_update);
    REQUIRE(packages[2].kind == NupContainer::PackageKind::Update);
    REQUIRE(packages[2].version == 131072);
    REQUIRE(packages[2].romfs_dir == 0xFFFFFFFF);
    REQUIRE(packages[3].kind == NupContainer::PackageKind::Addon);
    REQUIRE(packages[3].title_id == 0x0400ABCD00011001ULL);
    REQUIRE(packages[3].exefs_dir == 0xFFFFFFFF);
    REQUIRE(nup.FindBestUpdatePackage() == std::size_t{2});

    REQUIRE(PackedTree(nup.GetExeFSDir(0)) == SourceTree(root / "Base/ExeFS"));
    REQUIRE(PackedTree(nup.GetRomFSDir(0)) == SourceTree(root / "Base/RomFS"));
    REQUIRE(PackedTree(nup.GetExeFSDir(1)) == SourceTree(root / "updates/65536/exefs"));
    REQUIRE(PackedTree(nup.GetRomFSDir(1)) == SourceTree(root / "updates/65536/romfs"));
    REQUIRE(PackedTree(nup.GetExeFSDir(2)) == SourceTree(root / "updates/131072/exefs"));
    REQUIRE(PackedTree(nup.GetRomFSDir(3)) == SourceTree(root / "dlc/0400ABCD00011001/0/romfs"));
    REQUIRE_FALSE(nup.GetRomFSDir(0)->GetFile(".listing"));

    const auto bytes = ReadAll(archive);
    const auto files = RawFiles(bytes);
    std::map<std::string, std::vector<RawFile>> by_name;
    for (const auto& file : files) {
        by_name[file.name].push_back(file);
        if (file.size != 0) {
            REQUIRE(file.extent_offset % 16 == 0);
        }
    }
    const auto shared = by_name.at("shared.bin");
    REQUIRE(shared.size() == 3);
    for (const auto& file : shared) {
        REQUIRE(file.sha256 == Sha256(std::string(5000, 's')));
        REQUIRE(file.codec == 1);
        REQUIRE(file.extent_offset == shared[0].extent_offset);
        REQUIRE(file.extent_size == shared[0].extent_size);
    }
    const auto& empty = by_name.at("empty").at(0);
    REQUIRE(empty.size == 0);
    REQUIRE(empty.extent_offset == 0);
    REQUIRE(empty.extent_size == 0);
    REQUIRE(empty.codec == 0);
    REQUIRE(empty.sha256 == Sha256(""));
    // Highly compressible, but above the raw threshold.
    const auto& big = by_name.at("big.bin").at(0);
    REQUIRE(big.codec == 0);
    REQUIRE(big.extent_size == 64 * 1024);
    REQUIRE(big.sha256 == Sha256(std::string(64 * 1024, 'b')));
    // Incompressible, so stored raw.
    const auto& random = by_name.at("random.bin").at(0);
    REQUIRE(random.codec == 0);
    REQUIRE(random.extent_size == 3000);
    REQUIRE_FALSE(by_name.contains(".listing"));
}

TEST_CASE("NUP reads zstd members above the memory cache through a temporary file", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    std::string large(300 * 1024, '\0');
    u32 x = 7;
    for (auto& c : large) {
        x = x * 1664525 + 1013904223;
        c = static_cast<char>('a' + (x >> 28));
    }
    Put(root / "Base/RomFS/large.bin", large);
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options{.raw_threshold = 1024 * 1024};
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);
    for (const auto& file : RawFiles(ReadAll(archive))) {
        if (file.name == "large.bin") {
            REQUIRE(file.codec == 1);
        }
    }

    const auto spill_dir = t.path / "spill";
    FileSys::RealVfsFilesystem real;
    {
        // Members above 32 KiB do not fit the 64 KiB cache budget and are spilled to disk.
        NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read), 64 * 1024,
                         spill_dir};
        REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
        const auto file = nup.GetRomFSDir(0)->GetFile("large.bin");
        REQUIRE(file != nullptr);
        REQUIRE(file->GetSize() == large.size());

        std::string chunk(4096, '\0');
        for (size_t offset = 0; offset < large.size(); offset += chunk.size()) {
            const size_t count =
                file->Read(reinterpret_cast<u8*>(chunk.data()), chunk.size(), offset);
            REQUIRE(count == std::min(chunk.size(), large.size() - offset));
            REQUIRE(chunk.compare(0, count, large, offset, count) == 0);
        }
        for (const size_t offset : {size_t{0}, size_t{123456}, size_t{77}, large.size() - 5}) {
            const size_t count = file->Read(reinterpret_cast<u8*>(chunk.data()), 100, offset);
            REQUIRE(count == std::min<size_t>(100, large.size() - offset));
            REQUIRE(chunk.compare(0, count, large, offset, count) == 0);
        }
        REQUIRE(file->Read(reinterpret_cast<u8*>(chunk.data()), 10, large.size()) == 0);

#ifdef _WIN32
        REQUIRE(std::distance(fs::directory_iterator(spill_dir), fs::directory_iterator{}) > 0);
#else
        // Unlinked while open: nothing is left behind even if the process dies.
        REQUIRE(std::distance(fs::directory_iterator(spill_dir), fs::directory_iterator{}) == 0);
#endif
        REQUIRE(PackedTree(nup.GetRomFSDir(0)) == SourceTree(root / "Base/RomFS"));
        REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);
    }
    REQUIRE(std::distance(fs::directory_iterator(spill_dir), fs::directory_iterator{}) == 0);

    {
        NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read), 1024 * 1024,
                         spill_dir};
        REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
        const auto file = nup.GetRomFSDir(0)->GetFile("large.bin");
        REQUIRE(file != nullptr);
        std::string chunk(100, '\0');
        for (const size_t offset : {size_t{123456}, size_t{0}, size_t{77}, large.size() - 5}) {
            const size_t count = file->Read(reinterpret_cast<u8*>(chunk.data()), chunk.size(), offset);
            REQUIRE(count == std::min(chunk.size(), large.size() - offset));
            REQUIRE(chunk.compare(0, count, large, offset, count) == 0);
        }
        REQUIRE(file->Read(reinterpret_cast<u8*>(chunk.data()), 10, large.size()) == 0);
    }
}

TEST_CASE("NUP rejects a TOC whose counts or offsets wrap", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);
    const auto nup = ReadAll(archive);
    const auto no_patch = [](std::string&, u64) {};
    REQUIRE(StatusAfterPatch(nup, no_patch) == Loader::ResultStatus::Success);

    // 2^61 directories wrap dir_count * 0x18 back to the real record size.
    REQUIRE(StatusAfterPatch(nup, [](std::string& buf, u64 toc) {
                SetLe(buf, toc + 0x08, Le(buf, toc + 0x08, 8) + (1ULL << 61), 8);
            }) == Loader::ResultStatus::ErrorNUPBadFormat);

    const auto first_dir = [](const std::string& buf, u64 toc) {
        return toc + 0x30 + Le(buf, toc + 0x04, 4) * 0x40;
    };
    // first_child + child_count wraps to a small value.
    REQUIRE(StatusAfterPatch(nup, [&](std::string& buf, u64 toc) {
                SetLe(buf, first_dir(buf, toc) + 0x08, 0xFFFFFFFF, 4);
                SetLe(buf, first_dir(buf, toc) + 0x0C, 2, 4);
            }) == Loader::ResultStatus::ErrorNUPBadFormat);
}

TEST_CASE("NUP rejects a directory that contains its own ancestor", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    // Give the base RomFS directory the same children as the package root, which lists it.
    REQUIRE(StatusAfterPatch(ReadAll(archive), [](std::string& buf, u64 toc) {
                const u64 dirs = toc + 0x30 + Le(buf, toc + 0x04, 4) * 0x40;
                const u64 root_dir = Le(buf, toc + 0x30 + 0x08, 4);
                const u64 romfs_dir = Le(buf, toc + 0x30 + 0x10, 4);
                const u64 root_record = dirs + root_dir * 0x18;
                const u64 romfs_record = dirs + romfs_dir * 0x18;
                SetLe(buf, romfs_record + 0x08, Le(buf, root_record + 0x08, 4), 4);
                SetLe(buf, romfs_record + 0x0C, Le(buf, root_record + 0x0C, 4), 4);
            }) == Loader::ResultStatus::ErrorNUPBadFormat);
}

TEST_CASE("NUP marks updates standalone when the dump has no base", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "updates/65536/exefs/main", "main");
    Put(root / "updates/65536/exefs/main.npdm", Npdm(TitleId));
    Put(root / "updates/65536/romfs/file", "rom");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.GetPackages().size() == 1);
    REQUIRE(nup.GetPackages()[0].kind == NupContainer::PackageKind::Update);
    REQUIRE(nup.GetPackages()[0].standalone_update);
    REQUIRE(nup.GetPackages()[0].title_id == TitleId);
    REQUIRE(Read(nup.GetRomFSDir(0)->GetFile("file")) == "rom");
}

TEST_CASE("NUP packs a bare exefs/romfs dump as one base", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "ExeFS/main", "main");
    Put(root / "ExeFS/main.npdm", Npdm(TitleId));
    Put(root / "RomFS/file", "rom");
    Put(root / "notes.txt", "extra");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.GetPackages().size() == 1);
    REQUIRE(nup.GetPackages()[0].kind == NupContainer::PackageKind::Base);
    REQUIRE_FALSE(nup.GetPackages()[0].standalone_update);
    REQUIRE(Read(nup.GetExeFSDir(0)->GetFile("main")) == "main");
    REQUIRE(Read(nup.GetRomFSDir(0)->GetFile("file")) == "rom");
    const auto files = RawFiles(ReadAll(archive));
    REQUIRE(std::ranges::count(files, std::string{"notes.txt"}, &RawFile::name) == 1);
}

TEST_CASE("NUP low storage resumes and deletes the packed sources", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto copy = t.path / "copy" / "Game";
    fs::create_directories(copy);
    fs::copy(root, copy, fs::copy_options::recursive);
    const auto archive = t.path / "Game.nup";

    std::atomic_bool cancel = false;
    bool cancelled = false;
    FileSys::Nup::PackOptions options{.delete_sources = true, .chunk_bytes = 1};
    auto result = FileSys::Nup::PackDump(
        root, archive, options,
        [&](const auto& p) {
            if (p.files_done >= 4 && !cancelled) {
                cancel = true;
                cancelled = true;
            }
        },
        &cancel);
    REQUIRE(result == FileSys::Nup::PackResult::Cancelled);
    REQUIRE(FileSys::Nup::HasResumableJournal(archive));
    REQUIRE_FALSE(fs::exists(root / "Base/ExeFS/main"));
    REQUIRE_FALSE(fs::exists(root / "Base/ExeFS/main.npdm"));

    cancel = false;
    std::string error;
    REQUIRE(FileSys::Nup::PackDump(root, archive, options, {}, &cancel, &error) ==
            FileSys::Nup::PackResult::Success);
    INFO(error);
    REQUIRE_FALSE(fs::exists(archive.string() + ".journal"));
    REQUIRE_FALSE(fs::exists(archive.string() + ".part"));
    REQUIRE_FALSE(fs::exists(root / "Base/ExeFS"));
    REQUIRE_FALSE(fs::exists(root / "updates"));
    REQUIRE_FALSE(fs::exists(root / "dlc"));
    // The listing is not packed, so it is left behind with the folders holding it.
    REQUIRE(ReadAll(root / "Base/RomFS/.listing") == "listing");
    REQUIRE_FALSE(fs::exists(root / "Base/RomFS/shared.bin"));

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);
    REQUIRE(nup.GetPackages().size() == 4);
    const auto npdm = Npdm(TitleId);
    REQUIRE(nup.GetPackages()[0].npdm == std::vector<u8>(npdm.begin(), npdm.end()));
    REQUIRE(PackedTree(nup.GetRomFSDir(0)) == SourceTree(copy / "Base/RomFS"));
    REQUIRE(PackedTree(nup.GetRomFSDir(1)) == SourceTree(copy / "updates/65536/romfs"));

    // The resumed archive matches one packed in a single pass.
    const auto again = t.path / "again.nup";
    REQUIRE(FileSys::Nup::PackDump(copy, again) == FileSys::Nup::PackResult::Success);
    REQUIRE(ReadAll(archive) == ReadAll(again));
}

TEST_CASE("NUP rejects overwrite and a dump without NPDM", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "exefs/main", "main");
    Put(root / "romfs/a", "rom");
    const auto archive = t.path / "out.nup";
    const auto part = t.path / "out.nup.part";
    Put(archive, "existing");
    Put(part, "existing partial");
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::IoError);
    REQUIRE(ReadAll(archive) == "existing");
    REQUIRE(ReadAll(part) == "existing partial");
    fs::remove(archive);
    fs::remove(part);
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::InvalidSource);
    REQUIRE_FALSE(fs::exists(archive.string() + ".part"));
}

// Archives are meant to be byte-identical on every platform. A change to this hash means
// packing a dump no longer reproduces archives made by earlier builds (for example after a zstd
// update), so make it deliberately.
TEST_CASE("NUP output is reproducible", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    // Large and compressible, so it covers what used to be zstd's multithreaded path.
    Put(root / "Base/RomFS/large.bin", [] {
        std::string data(20 * 1024 * 1024, '\0');
        u32 x = 1;
        for (auto& c : data) {
            x = x * 1664525 + 1013904223;
            c = static_cast<char>('a' + (x >> 28));
        }
        return data;
    }());
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    std::string hex;
    for (const u8 b : Sha256(ReadAll(archive))) {
        hex += fmt::format("{:02x}", b);
    }
    // The mixed-case Base/RomFS directory supplies base version 1.0.0 on every platform.
    REQUIRE(hex == "718231e0974ca04c7be7bd6ed4334015b777c6e5f1ed51de23f899f81ee004ab");
}

TEST_CASE("NUP writes metadata overrides to the base and the newest update", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto probed = FileSys::Nup::ProbeMetadata(root);
    REQUIRE(probed.title_name.empty());
    REQUIRE(probed.icon.empty());
    // The version comes from the RomFS resource size table of the newest update that has one.
    REQUIRE(probed.display_version == "1.1.0");
    REQUIRE(probed.version_source == "update 65536");

    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Custom Name";
    options.metadata.icon = {0xFF, 0xD8, 0xFF, 0xD9};
    options.metadata.display_version = "9.8.7";
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    const auto& packages = nup.GetPackages();
    REQUIRE(packages.size() == 4);
    REQUIRE(packages[0].title_name == "Custom Name");
    REQUIRE(packages[0].icon == options.metadata.icon);
    REQUIRE(packages[0].display_version == "9.8.7");
    REQUIRE(packages[2].version == 131072);
    REQUIRE(packages[2].display_version == "9.8.7");
    REQUIRE(packages[1].display_version == "1.1.0");
}

TEST_CASE("NUP probes the version from the game data list tag", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "base/exefs/main", "main");
    Put(root / "base/exefs/main.npdm", Npdm(TitleId));
    Put(root / "base/romfs/GameData/GameDataList.Product.100.byml.zs", "x");
    Put(root / "base/romfs/System/Resource/ResourceSizeTable.Product.rsizetable.zs", "x");
    Put(root / "updates/458752/exefs/main", "main");
    Put(root / "updates/458752/exefs/main.npdm", Npdm(TitleId));
    Put(root / "updates/458752/romfs/GameData/GameDataList.Product.320.byml.zs", "x");
    Put(root / "updates/458752/romfs/GameData/GameDataList.Product.320.revision.txt", "1");

    auto probed = FileSys::Nup::ProbeMetadata(root);
    REQUIRE(probed.display_version == "3.2.0");
    REQUIRE(probed.version_source == "update 458752");

    fs::remove_all(root / "updates");
    probed = FileSys::Nup::ProbeMetadata(root);
    REQUIRE(probed.display_version == "1.0.0");
    REQUIRE(probed.version_source == "base");
}

TEST_CASE("NUP extracts a full dump and repacks it", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Extracted";
    std::string error;
    REQUIRE(FileSys::Nup::ExtractNup(archive, out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::Success);
    INFO(error);
    REQUIRE(SourceTree(out / "base/romfs") == SourceTree(root / "Base/RomFS"));
    REQUIRE(SourceTree(out / "base/exefs") == SourceTree(root / "Base/ExeFS"));
    REQUIRE(SourceTree(out / "updates/65536/romfs") == SourceTree(root / "updates/65536/romfs"));
    REQUIRE(SourceTree(out / "updates/65536/exefs") == SourceTree(root / "updates/65536/exefs"));
    REQUIRE(SourceTree(out / "updates/131072/exefs") ==
            SourceTree(root / "updates/131072/exefs"));
    REQUIRE(SourceTree(out / "dlc/0400ABCD00011001/0/romfs") ==
            SourceTree(root / "dlc/0400ABCD00011001/0/romfs"));

    const auto repacked = t.path / "Repacked.nup";
    REQUIRE(FileSys::Nup::PackDump(out, repacked) == FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem real;
    FileSys::NupContainer original{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    FileSys::NupContainer copy{real.OpenFile(repacked.string(), FileSys::OpenMode::Read)};
    REQUIRE(original.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(copy.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(original.GetPackages().size() == copy.GetPackages().size());
    REQUIRE(copy.VerifyIntegrity({}) == Loader::ResultStatus::Success);
}

TEST_CASE("NUP extracts a bare dump without a base wrapper", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "ExeFS/main", "main");
    Put(root / "ExeFS/main.npdm", Npdm(TitleId));
    Put(root / "RomFS/file", "rom");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Extracted";
    REQUIRE(FileSys::Nup::ExtractNup(archive, out) == FileSys::Nup::ExtractResult::Success);
    REQUIRE(SourceTree(out / "exefs") == SourceTree(root / "ExeFS"));
    REQUIRE(SourceTree(out / "romfs") == SourceTree(root / "RomFS"));
    REQUIRE_FALSE(fs::exists(out / "base"));
}

TEST_CASE("NUP extract refuses to overwrite", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Extracted";
    fs::create_directories(out);
    Put(out / "existing.txt", "x");
    std::string error;
    REQUIRE(FileSys::Nup::ExtractNup(archive, out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::IoError);
    REQUIRE(!error.empty());
}

TEST_CASE("NUP edits default-language metadata in place", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Before";
    options.metadata.publisher = "Before Inc";
    options.metadata.display_version = "1.0.0";
    options.metadata.icon = {0xFF, 0xD8, 0xFF, 0xD9};
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);

    const auto before = ReadAll(archive);
    FileSys::Nup::MetadataEdit edit;
    edit.title_name = "After";
    edit.publisher = "After Inc";
    edit.display_version = "2.0.0";
    edit.icon = std::vector<u8>{0x89, 0x50, 0x4E, 0x47};
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    FileSys::NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);
    REQUIRE(nup.GetPackages()[0].title_name == "After");
    REQUIRE(nup.GetPackages()[0].publisher == "After Inc");
    REQUIRE(nup.GetPackages()[0].display_version == "2.0.0");
    REQUIRE(nup.GetPackages()[0].icon == std::vector<u8>{0x89, 0x50, 0x4E, 0x47});

    const auto probed = FileSys::Nup::ProbeNupMetadata(archive);
    REQUIRE(probed.title_name == "After");
    REQUIRE(probed.publisher == "After Inc");
    REQUIRE(probed.icon == std::vector<u8>{0x89, 0x50, 0x4E, 0x47});

    FileSys::Nup::MetadataEdit clear;
    clear.title_name = "";
    clear.icon = std::vector<u8>{};
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, clear, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);
    FileSys::RealVfsFilesystem real2;
    FileSys::NupContainer cleared{real2.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(cleared.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(cleared.GetPackages()[0].title_name.empty());
    REQUIRE(cleared.GetPackages()[0].icon.empty());
    REQUIRE(cleared.VerifyIntegrity({}) == Loader::ResultStatus::Success);
    REQUIRE(ReadAll(archive) != before);

    FileSys::Nup::MetadataEdit noop;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, noop, &error) ==
            FileSys::Nup::EditResult::NoChange);
}

TEST_CASE("NUP extract refuses a non-empty directory without touching it", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Occupied";
    fs::create_directories(out);
    Put(out / "keep.txt", "precious");
    Put(out / "sub" / "keep2.txt", "precious");
    std::string error;
    REQUIRE(FileSys::Nup::ExtractNup(archive, out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::IoError);
    REQUIRE(!error.empty());
    REQUIRE(ReadAll(out / "keep.txt") == "precious");
    REQUIRE(ReadAll(out / "sub" / "keep2.txt") == "precious");
    REQUIRE_FALSE(fs::exists(out / "base"));
}

TEST_CASE("NUP extract removes output it created when it fails", "[nup]") {
    TempDir t;
    Put(t.path / "not-a-nup.bin", "junk");
    const auto out = t.path / "Created";
    std::string error;
    REQUIRE(FileSys::Nup::ExtractNup(t.path / "not-a-nup.bin", out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::InvalidSource);
    REQUIRE(!error.empty());
    REQUIRE_FALSE(fs::exists(out));

    const auto preexisting = t.path / "Preexisting";
    fs::create_directories(preexisting);
    REQUIRE(FileSys::Nup::ExtractNup(t.path / "not-a-nup.bin", preexisting, {}, nullptr,
                                     &error) == FileSys::Nup::ExtractResult::InvalidSource);
    REQUIRE(fs::exists(preexisting));
    REQUIRE(fs::is_empty(preexisting));
}

TEST_CASE("NUP extract cleans up after a progress callback fails", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Output";
    std::string error;
    const auto progress = [](const FileSys::Nup::PackProgress& state) {
        if (state.files_done != 0) {
            throw std::runtime_error{"progress failed"};
        }
    };
    CHECK(FileSys::Nup::ExtractNup(archive, out, progress, nullptr, &error) ==
          FileSys::Nup::ExtractResult::IoError);
    CHECK(error == "progress failed");
    CHECK_FALSE(fs::exists(out));
    CHECK(FileSys::Nup::ExtractNup(archive, out) == FileSys::Nup::ExtractResult::Success);
}

TEST_CASE("NUP extract fails on a member whose contents do not match its SHA-256", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    // Zero one stored extent in place: sizes and the TOC stay valid, only the bytes change.
    auto nup = ReadAll(archive);
    const auto records = RawFiles(nup);
    const auto it = std::ranges::find_if(
        records, [](const RawFile& f) { return f.name == "random.bin" && f.codec == 0; });
    REQUIRE(it != records.end());
    std::fill_n(nup.begin() + static_cast<std::ptrdiff_t>(it->extent_offset), it->extent_size,
                '\0');
    Put(archive, nup);

    const auto out = t.path / "Extracted";
    std::string error;
    REQUIRE(FileSys::Nup::ExtractNup(archive, out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::InvalidSource);
    INFO(error);
    const auto label =
        Common::FS::PathToUTF8String(fs::path{"base"} / "romfs" / "random.bin");
    REQUIRE(error.find(label) != std::string::npos);
    REQUIRE(error.find("SHA-256") != std::string::npos);
    REQUIRE_FALSE(fs::exists(out));
}

TEST_CASE("NUP edit propagates display version to the newest update", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    FileSys::RealVfsFilesystem real;
    {
        FileSys::NupContainer before{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        REQUIRE(before.GetStatus() == Loader::ResultStatus::Success);
        REQUIRE(before.GetPackages()[1].display_version == "1.1.0");
    }

    FileSys::Nup::MetadataEdit edit;
    edit.display_version = "7.7.7";
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real2;
    FileSys::NupContainer nup{real2.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);
    REQUIRE(nup.GetPackages()[0].display_version == "7.7.7");
    REQUIRE(nup.GetPackages()[2].display_version == "7.7.7");
    REQUIRE(nup.GetPackages()[1].display_version == "1.1.0");

    const auto probed = FileSys::Nup::ProbeNupMetadata(archive);
    REQUIRE(probed.display_version == "7.7.7");

    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::NoChange);
}

TEST_CASE("NUP loader exposes title and publisher through control data", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Packed";
    options.metadata.publisher = "Packed Inc";
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);

    const auto check = [&](const std::string& title, const std::string& publisher) {
        FileSys::RealVfsFilesystem real;
        Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        FileSys::NACP control;
        REQUIRE(loader.ReadControlData(control) == Loader::ResultStatus::Success);
        REQUIRE(control.GetApplicationName() == title);
        REQUIRE(control.GetDeveloperName() == publisher);
    };
    check("Packed", "Packed Inc");

    FileSys::Nup::MetadataEdit edit;
    edit.title_name = "Edited";
    edit.publisher = "Edited Inc";
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);
    check("Edited", "Edited Inc");
}

TEST_CASE("NUP loader reads base metadata when the program boots from the update", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    // The base package carries application metadata but no executable, so the program boots
    // from the update while the library still reads the base metadata.
    Put(root / "base/romfs/shared.bin", "base data");
    Put(root / "updates/65536/exefs/main", "update main");
    Put(root / "updates/65536/exefs/main.npdm", Npdm(TitleId));
    Put(root / "updates/65536/romfs/shared.bin", "update data");
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Before";
    options.metadata.publisher = "Before Inc";
    options.metadata.display_version = "2.0.1a";
    options.metadata.icon = {0xFF, 0xD8, 0xFF, 0xD9};
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);
    {
        FileSys::RealVfsFilesystem real;
        NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
        const auto base = nup.FindBasePackage();
        REQUIRE(base);
        REQUIRE(nup.GetExeFSDir(*base) == nullptr);
        REQUIRE(nup.GetPackages()[*base].title_name == "Before");
    }

    FileSys::Nup::MetadataEdit edit;
    edit.title_name = "After";
    edit.publisher = "After Inc";
    edit.icon = std::vector<u8>{0x89, 0x50, 0x4E, 0x47};
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    std::string title, version;
    REQUIRE(loader.ReadTitle(title) == Loader::ResultStatus::Success);
    REQUIRE(title == "After");
    REQUIRE(loader.ReadDisplayVersion(version) == Loader::ResultStatus::Success);
    REQUIRE(version == "2.0.1a");
    FileSys::NACP control;
    REQUIRE(loader.ReadControlData(control) == Loader::ResultStatus::Success);
    REQUIRE(control.GetApplicationName() == "After");
    REQUIRE(control.GetDeveloperName() == "After Inc");
    std::vector<u8> icon;
    REQUIRE(loader.ReadIcon(icon) == Loader::ResultStatus::Success);
    REQUIRE(icon == std::vector<u8>{0x89, 0x50, 0x4E, 0x47});
}

TEST_CASE("NUP edit applies name/icon/version to a metadata-less dump", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    // No metadata overrides: base has no title, icon or publisher, like a bare dump.
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);
    {
        FileSys::RealVfsFilesystem real;
        FileSys::NupContainer packed{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        REQUIRE(packed.GetStatus() == Loader::ResultStatus::Success);
        REQUIRE(packed.GetPackages()[0].title_name.empty());
        REQUIRE(packed.GetPackages()[0].icon.empty());
    }

    FileSys::Nup::MetadataEdit edit;
    edit.title_name = "Hyrule Warriors: Age of Imprisonment";
    edit.display_version = "1.0.3";
    edit.publisher = "Nintendo";
    edit.icon = std::vector<u8>{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A};
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    std::string title;
    REQUIRE(loader.ReadTitle(title) == Loader::ResultStatus::Success);
    REQUIRE(title == "Hyrule Warriors: Age of Imprisonment");
    std::vector<u8> icon;
    REQUIRE(loader.ReadIcon(icon) == Loader::ResultStatus::Success);
    REQUIRE(icon == std::vector<u8>{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A});
    FileSys::NACP control;
    REQUIRE(loader.ReadControlData(control) == Loader::ResultStatus::Success);
    REQUIRE(control.GetApplicationName() == "Hyrule Warriors: Age of Imprisonment");
    REQUIRE(control.GetDeveloperName() == "Nintendo");
    std::string version;
    REQUIRE(loader.ReadDisplayVersion(version) == Loader::ResultStatus::Success);
    REQUIRE(version == "1.0.3");
}

TEST_CASE("NUP edits localized titles and keeps the rest", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Default";
    options.metadata.icon = {0xFF, 0xD8, 0xFF, 0xD9};
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);

    FileSys::Nup::MetadataEdit edit;
    edit.localized_titles = std::vector<std::pair<std::string, std::string>>{
        {"de", "Standard"}, {"ja", "デフォルト"}, {"pt-br", "Padrão"}};
    std::string error;
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, edit, &error) ==
            FileSys::Nup::EditResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    {
        FileSys::NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
        REQUIRE(nup.VerifyIntegrity({}) == Loader::ResultStatus::Success);
        REQUIRE(nup.GetPackages()[0].title_name == "Default");
        REQUIRE(nup.GetPackages()[0].icon == std::vector<u8>{0xFF, 0xD8, 0xFF, 0xD9});
        REQUIRE(nup.GetPackages()[0].localized_titles == edit.localized_titles.value());
    }
    REQUIRE(FileSys::Nup::ProbeNupMetadata(archive).localized_titles ==
            edit.localized_titles.value());

    // Editing only the default name leaves the localized titles alone; an empty list clears them.
    FileSys::Nup::MetadataEdit rename;
    rename.title_name = "Renamed";
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, rename, &error) ==
            FileSys::Nup::EditResult::Success);
    REQUIRE(FileSys::Nup::ProbeNupMetadata(archive).localized_titles ==
            edit.localized_titles.value());

    FileSys::Nup::MetadataEdit clear;
    clear.localized_titles = std::vector<std::pair<std::string, std::string>>{};
    REQUIRE(FileSys::Nup::EditNupMetadata(archive, clear, &error) ==
            FileSys::Nup::EditResult::Success);
    FileSys::NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetPackages()[0].localized_titles.empty());
    REQUIRE(nup.GetPackages()[0].title_name == "Renamed");
}

TEST_CASE("NUP exposes only the newest DLC RomFS for the running application", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    Put(root / "dlc/0400ABCD00011001/65536/romfs/addon.bin", "new addon");
    Put(root / "dlc/0400ABCD00011002/0/romfs/second.bin", "second addon");
    Put(root / "dlc/0400ABCD00021001/0/romfs/foreign.bin", "other game");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive, {}, {}, nullptr, nullptr) ==
            FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem real;
    std::vector<std::pair<u64, FileSys::VirtualFile>> addons;
    {
        NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
        addons = nup.GetAddonRomFS(TitleId);
        REQUIRE(nup.GetAddonRomFS(0x0400ABCD00030000ULL).empty());
        // Listing matches the mounted selection without opening any RomFS.
        const auto packages = nup.GetAddonPackages(TitleId);
        REQUIRE(packages.size() == 2);
        REQUIRE(packages[0].title_id == TitleId + 0x1001);
        REQUIRE(packages[0].version == 65536);
        REQUIRE(packages[1].title_id == TitleId + 0x1002);
        REQUIRE(packages[1].version == 0);
        REQUIRE(nup.GetAddonPackages(0x0400ABCD00030000ULL).empty());
    }
    // The loader reports the same selection to frontends listing add-on content.
    {
        Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
        std::vector<std::pair<u64, u32>> content;
        REQUIRE(loader.ReadAddOnContent(content) == Loader::ResultStatus::Success);
        REQUIRE(content.size() == 2);
        REQUIRE(content[0].first == TitleId + 0x1001);
        REQUIRE(content[0].second == 65536);
        REQUIRE(content[1].first == TitleId + 0x1002);
        REQUIRE(content[1].second == 0);
    }
    // Published RomFS files must retain their backing container after loader teardown.
    REQUIRE(addons.size() == 2);
    REQUIRE(addons[0].first == TitleId + 0x1001);
    auto first = FileSys::ExtractRomFS(addons[0].second);
    REQUIRE(first);
    REQUIRE(Read(first->GetFile("addon.bin")) == "new addon");
    REQUIRE(addons[1].first == TitleId + 0x1002);
    auto second = FileSys::ExtractRomFS(addons[1].second);
    REQUIRE(second);
    REQUIRE(Read(second->GetFile("second.bin")) == "second addon");
}

TEST_CASE("NUP preserves edition control metadata and legacy DLC ownership", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    fs::rename(root / "dlc/0400ABCD00011001", root / "dlc/0100ABCD00011001");
    FileSys::NACP control;
    control.raw.save_data_owner_id = 0x0100ABCD00010000ULL;
    control.raw.dlc_base_title_id = 0x0100ABCD00011000ULL;
    control.raw.initial_program_index = 1;
    control.raw.accessible_program_index_flags = 3;
    const auto bytes = control.GetRawBytes();
    Put(root / "Base/control.nacp",
        std::string_view{reinterpret_cast<const char*>(bytes.data()), bytes.size()});
    const auto archive = t.path / "Game.nup";
    FileSys::Nup::PackOptions options;
    options.metadata.title_name = "Native Edition Override";
    options.metadata.display_version = "9.8.7";
    REQUIRE(FileSys::Nup::PackDump(root, archive, options) == FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem real;
    Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    FileSys::NACP restored;
    REQUIRE(loader.ReadControlData(restored) == Loader::ResultStatus::Success);
    REQUIRE(restored.GetRawBytes() == bytes);
    std::string title, version;
    REQUIRE(loader.ReadTitle(title) == Loader::ResultStatus::Success);
    REQUIRE(title == "Native Edition Override");
    REQUIRE(loader.ReadDisplayVersion(version) == Loader::ResultStatus::Success);
    REQUIRE(version == "9.8.7");
    REQUIRE(restored.GetDLCBaseTitleId() == 0x0100ABCD00011000ULL);
    REQUIRE(restored.GetTitleId() == 0x0100ABCD00010000ULL);
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    const auto addons = nup.GetAddonRomFS(0x0100ABCD00010000ULL);
    REQUIRE(addons.size() == 1);
    REQUIRE(addons[0].first == 0x0100ABCD00011001ULL);
    const auto data = FileSys::ExtractRomFS(addons[0].second);
    REQUIRE(data);
    REQUIRE(Read(data->GetFile("addon.bin")) == "addon data");
    // The edition program follows its NACP to the legacy DLC base, not its own title ID.
    std::vector<std::pair<u64, u32>> content;
    REQUIRE(loader.ReadAddOnContent(content) == Loader::ResultStatus::Success);
    REQUIRE(content.size() == 1);
    REQUIRE(content[0].first == 0x0100ABCD00011001ULL);
    REQUIRE(content[0].second == 0);
    REQUIRE(StatusAfterPatch(ReadAll(archive), [](std::string& bytes_, u64 toc) {
                const u64 meta = Le(bytes_, toc + 0x30 + 0x20, 8);
                REQUIRE(Le(bytes_, meta, 2) == 1); // The first TLV is the NPDM.
                SetLe(bytes_, meta, 2, 2); // A short NPDM cannot be accepted as a raw NACP.
            }) == Loader::ResultStatus::ErrorNUPBadFormat);
}

TEST_CASE("NUP keeps every program of a multi-program application", "[nup]") {
    // A Switch 2 Edition style title: program index 1 starts and reads program index 0.
    constexpr u64 Index0 = TitleId;
    constexpr u64 Index1 = TitleId + 1;
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "base/exefs/main", "index 1 main");
    Put(root / "base/exefs/main.npdm", Npdm(Index1));
    Put(root / "base/romfs/one.bin", "one");
    Put(root / "updates/65536/exefs/main", "index 1 update");
    Put(root / "updates/65536/exefs/main.npdm", Npdm(Index1));
    Put(root / "updates/65536/romfs/one.bin", "one updated");
    const auto other = root / "programs" / fmt::format("{:016X}", Index0);
    Put(other / "exefs/main", "index 0 main");
    Put(other / "exefs/main.npdm", Npdm(Index0));
    Put(other / "romfs/zero.bin", "zero");
    Put(other / "romfs/kept.bin", "kept");
    Put(other / "updates/131072/exefs/main.npdm", Npdm(Index0));
    Put(other / "updates/131072/romfs/zero.bin", "zero updated");
    const auto archive = t.path / "Game.nup";
    std::string error;
    REQUIRE(FileSys::Nup::PackDump(root, archive, {}, {}, nullptr, &error) ==
            FileSys::Nup::PackResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.GetProgramIds() == std::vector<u64>{Index0, Index1});
    // base/ is the program that starts, even though index 0 sorts first.
    REQUIRE(nup.FindLaunchProgram() == Index1);
    REQUIRE(nup.FindLaunchProgram(0) == Index1);
    const auto base1 = nup.FindBasePackage();
    REQUIRE(base1.has_value());
    REQUIRE(nup.GetPackages()[*base1].title_id == Index1);
    REQUIRE(nup.GetPackages()[*base1].launch_program);
    // Each program takes only its own updates.
    REQUIRE(nup.GetPackages()[*nup.FindBestUpdatePackage()].version == 65536);
    REQUIRE(nup.GetPackages()[*nup.FindBestUpdatePackage(Index0)].version == 131072);
    REQUIRE(Read(nup.GetProgramRomFSDir(Index1)->GetFile("one.bin")) == "one updated");
    const auto romfs0 = nup.GetProgramRomFSDir(Index0);
    REQUIRE(Read(romfs0->GetFile("zero.bin")) == "zero updated");
    REQUIRE(Read(romfs0->GetFile("kept.bin")) == "kept");
    REQUIRE(romfs0->GetFile("one.bin") == nullptr);

    Loader::AppLoader_NUP loader{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    u64 started{};
    REQUIRE(loader.ReadProgramId(started) == Loader::ResultStatus::Success);
    REQUIRE(started == Index1);
    std::vector<u64> ids;
    REQUIRE(loader.ReadProgramIds(ids) == Loader::ResultStatus::Success);
    REQUIRE(ids == std::vector<u64>{Index1, Index0});
    FileSys::VirtualFile other_romfs;
    REQUIRE(loader.ReadProgramRomFS(Index0, other_romfs) == Loader::ResultStatus::Success);
    REQUIRE(other_romfs != nullptr);
    FileSys::VirtualFile missing;
    REQUIRE(loader.ReadProgramRomFS(TitleId + 2, missing) != Loader::ResultStatus::Success);

    // A relaunch with a program index starts that program instead.
    REQUIRE(nup.FindLaunchProgram(1) == Index1);

    const auto out = t.path / "Extracted";
    REQUIRE(FileSys::Nup::ExtractNup(archive, out, {}, nullptr, &error) ==
            FileSys::Nup::ExtractResult::Success);
    REQUIRE(SourceTree(out / "base/romfs") == SourceTree(root / "base/romfs"));
    REQUIRE(SourceTree(out / "programs" / fmt::format("{:016X}", Index0) / "romfs") ==
            SourceTree(other / "romfs"));
    REQUIRE(SourceTree(out / "programs" / fmt::format("{:016X}", Index0) / "updates/131072") ==
            SourceTree(other / "updates/131072"));
}

TEST_CASE("NUP packs a dump with program/<index> folders", "[nup]") {
    // A Switch 2 Edition update dump: program 0 is the Switch 1 game, program 1 the edition,
    // and the add-on carries its own base and update.
    constexpr u64 Switch1 = 0x0100ABCD00010000ULL;
    constexpr u64 Edition = 0x0400ABCD00010001ULL;
    constexpr u64 Addon = 0x0100ABCD00011001ULL;
    TempDir t;
    const auto root = t.path / "Game";
    const auto update = root / "updates/327680/program";
    Put(update / "0/exefs/main", "switch 1 main");
    Put(update / "0/exefs/main.npdm", Npdm(Switch1));
    Put(update / "0/romfs/data.bin", "switch 1 data");
    Put(update / "1/exefs/main", "edition main");
    Put(update / "1/exefs/main.npdm", Npdm(Edition));
    Put(update / "1/romfs/System/RegionLangMask.txt", "mask");
    const auto addon = root / "dlc" / fmt::format("{:016X}", Addon) / "0";
    Put(addon / "base/program/0/romfs/pack.bin", "addon v0");
    Put(addon / "updates/131072/program/0/romfs/pack.bin", "addon v2");

    REQUIRE(FileSys::Nup::IsLooseDump(root));
    REQUIRE(FileSys::Nup::DumpRootFromMain(update / "1/exefs/main") == root);
    REQUIRE(FileSys::Nup::DumpRootFromMain(update / "0/exefs") == root);

    const auto archive = t.path / "Game.nup";
    std::string error;
    REQUIRE(FileSys::Nup::PackDump(root, archive, {}, {}, nullptr, &error) ==
            FileSys::Nup::PackResult::Success);
    INFO(error);

    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    REQUIRE(nup.GetProgramIds() == std::vector<u64>{Switch1, Edition});
    REQUIRE(nup.FindLaunchProgram() == Edition);
    for (const auto& package : nup.GetPackages()) {
        if (package.kind == NupContainer::PackageKind::Update) {
            REQUIRE(package.standalone_update);
            REQUIRE(package.version == 327680);
            REQUIRE(package.launch_program == (package.title_id == Edition));
        }
    }
    REQUIRE(Read(nup.GetProgramRomFSDir(Edition)->GetSubdirectory("System")->GetFile(
                "RegionLangMask.txt")) == "mask");
    REQUIRE(Read(nup.GetProgramRomFSDir(Switch1)->GetFile("data.bin")) == "switch 1 data");

    // Only the newest add-on tree is packed, with its version.
    const auto addons = nup.GetAddonPackages(Switch1);
    REQUIRE(addons.size() == 1);
    REQUIRE(addons[0].title_id == Addon);
    REQUIRE(addons[0].version == 131072);
    const auto addon_romfs = nup.GetAddonRomFS(Switch1);
    REQUIRE(addon_romfs.size() == 1);
    REQUIRE(Read(FileSys::ExtractRomFS(addon_romfs[0].second)->GetFile("pack.bin")) ==
            "addon v2");
}

TEST_CASE("NUP mounts the romfs beside a program folder's ExeFS", "[nup]") {
    // Xenoblade Chronicles 3 - Switch 2 Edition dumps: the record names program/1/exefs only.
    constexpr u64 Edition = 0x0400ABCD00010001ULL;
    TempDir t;
    const auto root = t.path / "Game";
    const auto program = root / "updates/786432/program/1";
    Put(program / "exefs/main", "edition main");
    Put(program / "exefs/main.npdm", Npdm(Edition));
    Put(program / "romfs/dlcver.bin", "version");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    auto nup = ReadAll(archive);
    const u64 toc = Le(nup, 0x08, 8);
    REQUIRE(Le(nup, toc + 0x04, 4) == 1);
    SetLe(nup, toc + 0x30 + 0x10, 0xFFFFFFFF, 4);
    const auto hash = Sha256(std::string_view{nup}.substr(toc, Le(nup, 0x10, 8)));
    std::copy(hash.begin(), hash.end(), nup.begin() + 0x18);
    const auto file = std::make_shared<FileSys::VectorVfsFile>(
        std::vector<u8>(nup.begin(), nup.end()), "Game.nup");

    NupContainer container{file};
    REQUIRE(container.GetStatus() == Loader::ResultStatus::Success);
    const auto romfs = container.GetProgramRomFSDir(Edition);
    REQUIRE(romfs != nullptr);
    REQUIRE(Read(romfs->GetFile("dlcver.bin")) == "version");

    Loader::AppLoader_NUP loader{file};
    FileSys::VirtualFile image;
    REQUIRE(loader.ReadRomFS(image) == Loader::ResultStatus::Success);
    REQUIRE(Read(FileSys::ExtractRomFS(image)->GetFile("dlcver.bin")) == "version");
}

TEST_CASE("NUP serves legacy edition DLC under the native data ID", "[nup]") {
    constexpr u64 Edition = 0x040015100B514001ULL;
    constexpr u64 LegacyBase = 0x010015100B514000ULL;
    constexpr u64 NativeBase = 0x040015100B514000ULL;
    constexpr u64 LegacyAddon = LegacyBase + 0x1001;
    constexpr u64 NativeAddon = NativeBase + 0x1001;
    TempDir temp;
    const auto root = temp.path / "Wonder";
    const auto update = root / "updates/327680/program/1";
    Put(update / "exefs/main", "edition main");
    Put(update / "exefs/main.npdm", Npdm(Edition));
    Put(update / "romfs/data.bin", "edition data");
    Put(root / "dlc/010015100B515001/0/updates/131072/program/0/romfs/addon.bin",
        "legacy add-on");

    bool has_native_addon = false;
    SECTION("Legacy package only") {}
    SECTION("Both platform packages are present") {
        has_native_addon = true;
        Put(root / "dlc/040015100B515001/0/romfs/addon.bin", "native add-on");
    }

    const auto archive = temp.path / "Wonder.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive, {}, {}, nullptr, nullptr) ==
            FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem vfs;
    const auto file = vfs.OpenFile(archive.string(), FileSys::OpenMode::Read);
    Loader::AppLoader_NUP loader{file};
    std::vector<std::pair<u64, u32>> content;
    REQUIRE(loader.ReadAddOnContent(content) == Loader::ResultStatus::Success);
    REQUIRE(content.size() == 1);
    CHECK(content[0].first == (has_native_addon ? NativeAddon : LegacyAddon));
    CHECK(content[0].second == (has_native_addon ? 0 : 131072));

    NupContainer nup{file};
    FileSys::SetLooseAOC(nup.GetAddonRomFS(NativeBase, LegacyBase), Edition);
    SCOPE_EXIT { FileSys::SetLooseAOC({}); };
    const auto registered = FileSys::GetLooseAOCTitleIDs();
    CHECK(std::ranges::count(registered, NativeAddon) == 1);
    CHECK(std::ranges::count(registered, LegacyAddon) == 1);

    Core::System system;
    FileSys::ContentProviderUnion provider;
    const FileSys::RomFSFactory factory{loader, provider, system.GetFileSystemController()};
    const auto read_addon = [&](u64 id) {
        const auto romfs =
            factory.Open(id, FileSys::StorageId::None, FileSys::ContentRecordType::Data);
        REQUIRE(romfs);
        const auto tree = FileSys::ExtractRomFS(romfs);
        REQUIRE(tree);
        return Read(tree->GetFile("addon.bin"));
    };
    CHECK(read_addon(LegacyAddon) == "legacy add-on");
    CHECK(read_addon(NativeAddon) == (has_native_addon ? "native add-on" : "legacy add-on"));
    CHECK_FALSE(factory.Open(NativeAddon + 1, FileSys::StorageId::None,
                             FileSys::ContentRecordType::Data));
    CHECK_FALSE(FileSys::SystemArchive::SynthesizeSystemArchive(NativeAddon + 1));
}

TEST_CASE("NUP single-program containers apply every update as in v1.0", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    MakeDump(root);
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(archive.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetProgramIds() == std::vector<u64>{TitleId});
    REQUIRE(nup.FindLaunchProgram(1) == TitleId);
    REQUIRE_FALSE(nup.GetPackages()[0].launch_program);
    REQUIRE(nup.FindBestUpdatePackage() == std::size_t{2});
    REQUIRE(nup.FindBestUpdatePackage(0x0400ABCD00010005ULL) == std::size_t{2});
}

TEST_CASE("NUP removes temporary files that earlier runs left behind", "[nup]") {
    TempDir t;
    const auto dir = t.path / "spill";
    // A process ID above any system's limit is never running.
    Put(dir / "4294967294-0123456789abcdef-8.tmp", "dead owner");
    const auto own = fmt::format("{}-0123456789abcdef-9.tmp",
                                 FileSys::NupContainer::CurrentProcessIdForSpills());
    Put(dir / own, "this process");
    Put(dir / "0123456789abcdef-8.tmp", "old build, old");
    Put(dir / "fedcba9876543210-8.tmp", "old build, recent");
    Put(dir / "notes.txt", "not ours");
    fs::last_write_time(dir / "0123456789abcdef-8.tmp",
                        fs::file_time_type::clock::now() - std::chrono::hours{2});

    FileSys::NupContainer::RemoveLeftoverSpills(dir);

    REQUIRE_FALSE(fs::exists(dir / "4294967294-0123456789abcdef-8.tmp"));
    REQUIRE(fs::exists(dir / own));
    REQUIRE_FALSE(fs::exists(dir / "0123456789abcdef-8.tmp"));
    REQUIRE(fs::exists(dir / "fedcba9876543210-8.tmp"));
    REQUIRE(fs::exists(dir / "notes.txt"));
}

TEST_CASE("NUP extract keeps add-on versions so repacking preserves them", "[nup]") {
    TempDir t;
    const auto root = t.path / "Game";
    Put(root / "base/exefs/main", "main");
    Put(root / "base/exefs/main.npdm", Npdm(TitleId));
    Put(root / "base/romfs/file", "rom");
    Put(root / "dlc/0400ABCD00011001/393216/romfs/addon.bin", "addon v6");
    const auto archive = t.path / "Game.nup";
    REQUIRE(FileSys::Nup::PackDump(root, archive) == FileSys::Nup::PackResult::Success);

    const auto out = t.path / "Extracted";
    REQUIRE(FileSys::Nup::ExtractNup(archive, out) == FileSys::Nup::ExtractResult::Success);
    REQUIRE(fs::exists(out / "dlc/0400ABCD00011001/393216/romfs/addon.bin"));

    const auto repacked = t.path / "Repacked.nup";
    REQUIRE(FileSys::Nup::PackDump(out, repacked) == FileSys::Nup::PackResult::Success);
    FileSys::RealVfsFilesystem real;
    NupContainer nup{real.OpenFile(repacked.string(), FileSys::OpenMode::Read)};
    REQUIRE(nup.GetStatus() == Loader::ResultStatus::Success);
    const auto addon = nup.FindPackage(NupContainer::PackageKind::Addon);
    REQUIRE(addon.has_value());
    REQUIRE(nup.GetPackages()[*addon].version == 393216);
}
