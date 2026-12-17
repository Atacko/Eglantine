// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <filesystem>
#include <fstream>

#include <catch2/catch_test_macros.hpp>

#include "common/common_types.h"
#include "frontend_common/nx_archive.h"

using namespace FrontendCommon::NxArchive;

namespace {

struct TempDir {
    std::filesystem::path path;
    explicit TempDir(const char* name) : path{std::filesystem::temp_directory_path() / name} {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::permissions(path, std::filesystem::perms::owner_all, ec);
        std::filesystem::remove_all(path, ec);
    }
};

}

TEST_CASE("NX tools: saved archives get the .nx extension", "[frontend][nx]") {
    CHECK(WithNxExtension("/games/Game") == "/games/Game.nx");
    CHECK(WithNxExtension("/games/Game.nsp") == "/games/Game.nsp.nx");
    CHECK(WithNxExtension("/games/Game.nx") == "/games/Game.nx");
    CHECK(WithNxExtension("/games/Game.NX") == "/games/Game.NX");
    CHECK(WithNxExtension("nx") == "nx.nx");
}

TEST_CASE("NX tools: listing a folder never throws", "[frontend][nx]") {
    TempDir dir{"lichii-nx-regular-files"};
    std::ofstream{dir.path / "update.nsp"} << "x";
    std::filesystem::create_directory(dir.path / "sub");
    const auto files = RegularFiles(dir.path);
    REQUIRE(files.size() == 1);
    CHECK(files.front().filename() == "update.nsp");

    CHECK(RegularFiles(dir.path / "missing").empty());
    CHECK(RegularFiles(dir.path / "update.nsp").empty());
    std::filesystem::permissions(dir.path, std::filesystem::perms::none);
    CHECK_NOTHROW(RegularFiles(dir.path));
}

TEST_CASE("NX tools: an untouched file-name title is not written", "[frontend][nx]") {
    CHECK_FALSE(IsTitleEdit("My Game", "My Game"));
    CHECK_FALSE(IsTitleEdit("", "My Game"));
    CHECK(IsTitleEdit("My Game (EU)", "My Game"));
}

TEST_CASE("NX tools: the update folder below a picked parent is found", "[frontend][nx]") {
    TempDir dir{"lichii-nx-update-folder"};
    const auto update = dir.path / "updates" / "65536";
    std::filesystem::create_directories(update / "exefs");
    std::ofstream{dir.path / "updates" / "readme.txt"} << "x";
    CHECK(UpdateFolder(update) == update);
    CHECK(UpdateFolder(dir.path / "updates") == update);
    CHECK(UpdateFolder(dir.path) == update);

    std::filesystem::create_directories(dir.path / "updates" / "131072" / "exefs");
    CHECK(UpdateFolder(dir.path / "updates") == dir.path / "updates");
    CHECK(UpdateFolder(dir.path / "missing") == dir.path / "missing");
}

namespace {

void Put(const std::filesystem::path& path, const std::string& data) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream{path, std::ios::binary} << data;
}

std::string Npdm(u64 program_id, bool switch2) {
    std::string npdm(0x600, '\0');
    npdm.replace(0, 4, "META");
    const auto put32 = [&](std::size_t at, u32 value) {
        for (int i = 0; i < 4; ++i) {
            npdm[at + i] = static_cast<char>(value >> (8 * i));
        }
    };
    put32(0x70, 0x80);
    put32(0x78, 0x100);
    npdm.replace(0x80, 4, "ACI0");
    for (int i = 0; i < 8; ++i) {
        npdm[0x90 + i] = static_cast<char>(program_id >> (8 * i));
    }
    npdm.replace(0x100 + (switch2 ? 0x300 : 0x200), 4, "ACID");
    return npdm;
}

std::string Nacp(const std::string& version, u64 save_data_owner) {
    std::string nacp(0x4000, '\0');
    nacp.replace(0x3060, version.size(), version);
    for (int i = 0; i < 8; ++i) {
        nacp[0x3078 + i] = static_cast<char>(save_data_owner >> (8 * i));
    }
    return nacp;
}

}

TEST_CASE("NX tools: plain dumps need no import manifest", "[frontend][nx]") {
    TempDir dir{"eglantine-nx-manifest-plain"};
    Put(dir.path / "base/exefs/main.npdm", Npdm(0x0100ABCD00010000, false));
    Put(dir.path / "base/romfs/a.bin", "a");
    Put(dir.path / "dlc/0100ABCD00011001/0/romfs/b.bin", "b");
    std::string error;
    CHECK(TreeImportManifest(dir.path, error).empty());
    CHECK(error.empty());
}

TEST_CASE("NX tools: program folders and add-on updates get an import manifest",
          "[frontend][nx]") {
    TempDir dir{"eglantine-nx-manifest-programs"};
    const auto update = dir.path / "updates/327680/program";
    Put(update / "0/exefs/main.npdm", Npdm(0x0100ABCD00010000, false));
    Put(update / "0/romfs/a.bin", "a");
    Put(update / "0/meta/Patch_0100abcd00010800.cnmt", "m");
    Put(update / "0/.listing", "l");
    Put(update / "1/exefs/main.npdm", Npdm(0x0400ABCD00010001, true));
    Put(update / "1/romfs/System/RegionLangMask.txt", "r");
    Put(update / "1/control/control.nacp", Nacp("1.2.1", 0x0100ABCD00010000));
    Put(update / "1/control/icon_AmericanEnglish.dat", "i");
    Put(update / "1/control/icon_Thai.dat", "i");
    const auto addon = dir.path / "dlc/0100abcd00011001/0";
    Put(addon / "base/program/0/romfs/pack.bin", "v0");
    Put(addon / "updates/131072/program/0/romfs/pack.bin", "v2");

    std::string error;
    const auto manifest = TreeImportManifest(dir.path, error);
    INFO(error);
    REQUIRE(error.empty());
    CHECK(manifest ==
          "NXIMPORT\t1\n"
          "snapshot\tp0100abcd00010000-327680\tupdates/327680/program/0\tswitch2\t"
          "0100abcd00010000\t0100abcd00010000\tauxiliary\tstandalone-update\t327680\tcomplete\t"
          "materialized-v1\tmeta-acid2048-v1\n"
          "data-view\tp0100abcd00010000-327680\tmeta\n"
          "exclude\tp0100abcd00010000-327680\t.listing\n"
          "snapshot\tp0400abcd00010001-327680\tupdates/327680/program/1\tswitch2\t"
          "0100abcd00010000\t0400abcd00010001\tprimary\tstandalone-update\t327680\tcomplete\t"
          "materialized-v1\tmeta-acid3072-v1\n"
          "data-view\tp0400abcd00010001-327680\tcontrol\n"
          "nacp\tp0400abcd00010001-327680\tupdates/327680/program/1/control/control.nacp\n"
          "display-version\tp0400abcd00010001-327680\t1.2.1\n"
          "icon\tp0400abcd00010001-327680\tAmericanEnglish\t"
          "updates/327680/program/1/control/icon_AmericanEnglish.dat\n"
          "snapshot\tdlc-0100abcd00011001-131072\tdlc/0100abcd00011001/0/updates/131072/program/0\t"
          "switch2\t0100abcd00010000\t-\tnone\tdlc\t131072\tcomplete\tmaterialized-v1\tnone\n"
          "addon\tdlc-0100abcd00011001-131072\t0100abcd00011001\n");
}

TEST_CASE("NX tools: an update of a program with a base depends on it", "[frontend][nx]") {
    TempDir dir{"eglantine-nx-manifest-base"};
    Put(dir.path / "base/program/0/exefs/main.npdm", Npdm(0x0400ABCD00010000, true));
    Put(dir.path / "updates/65536/program/0/exefs/main.npdm", Npdm(0x0400ABCD00010000, true));
    std::string error;
    const auto manifest = TreeImportManifest(dir.path, error);
    REQUIRE(error.empty());
    CHECK(manifest.find("\tprimary\tbase\t0\t") != std::string::npos);
    CHECK(manifest.find("\tprimary\tupdate\t65536\t") != std::string::npos);
    CHECK(manifest.find("dependency\tp0400abcd00010000-65536\trequired-base\t"
                        "p0400abcd00010000-base\n") != std::string::npos);

    Put(dir.path / "base/program/0/control.nacp", "x");
    CHECK(TreeImportManifest(dir.path, error).empty());
    CHECK(error.find("base/program/0/control.nacp") != std::string::npos);
}
