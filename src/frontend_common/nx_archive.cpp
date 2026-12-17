// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <string_view>

#include <fmt/format.h>

#include "common/common_types.h"
#include "core/file_sys/control_metadata.h"
#include "frontend_common/nx_archive.h"

namespace FrontendCommon::NxArchive {

std::string WithNxExtension(std::string path) {
    constexpr std::string_view extension = ".nx";
    const bool has_extension =
        path.size() >= extension.size() &&
        std::equal(extension.begin(), extension.end(), path.end() - extension.size(),
                   [](char a, char b) { return a == std::tolower(static_cast<unsigned char>(b)); });
    if (!has_extension) {
        path += extension;
    }
    return path;
}

std::vector<std::filesystem::path> RegularFiles(const std::filesystem::path& directory) {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(directory, ec), end; !ec && it != end;
         it.increment(ec)) {
        if (std::error_code type_ec; it->is_regular_file(type_ec)) {
            files.push_back(it->path());
        }
    }
    return files;
}

bool IsTitleEdit(std::string_view edited, std::string_view shown) {
    return !edited.empty() && edited != shown;
}

std::filesystem::path UpdateFolder(const std::filesystem::path& chosen) {
    std::error_code ec;
    auto folder = chosen;
    for (int depth = 0; depth < 3 && !std::filesystem::is_directory(folder / "exefs", ec);
         ++depth) {
        std::optional<std::filesystem::path> only;
        for (std::filesystem::directory_iterator it(folder, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (std::error_code type_ec; !it->is_directory(type_ec)) {
                continue;
            }
            if (only) {
                return chosen;
            }
            only = it->path();
        }
        if (ec || !only) {
            return chosen;
        }
        folder = *only;
    }
    return std::filesystem::is_directory(folder / "exefs", ec) ? folder : chosen;
}

namespace {

namespace fs = std::filesystem;

std::string Lower(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string Utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return {text.begin(), text.end()};
}

fs::path FindDirectory(const fs::path& parent, std::string_view name) {
    std::error_code ec;
    for (fs::directory_iterator it(parent, ec), end; !ec && !parent.empty() && it != end;
         it.increment(ec)) {
        if (std::error_code type_ec; it->is_directory(type_ec) &&
                                     Lower(Utf8(it->path().filename())) == name) {
            return it->path();
        }
    }
    return {};
}

std::optional<u64> ParseNumber(std::string_view text, int base) {
    u64 value{};
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), value, base);
    if (text.empty() || ec != std::errc{} || ptr != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::vector<std::pair<u64, fs::path>> NumberedDirs(const fs::path& parent) {
    std::vector<std::pair<u64, fs::path>> dirs;
    std::error_code ec;
    for (fs::directory_iterator it(parent, ec), end; !ec && !parent.empty() && it != end;
         it.increment(ec)) {
        std::error_code type_ec;
        if (const auto number = ParseNumber(Utf8(it->path().filename()), 10);
            number && it->is_directory(type_ec)) {
            dirs.emplace_back(*number, it->path());
        }
    }
    std::ranges::sort(dirs);
    return dirs;
}

std::vector<fs::path> ProgramDirs(const fs::path& storage) {
    std::vector<fs::path> dirs;
    for (auto& [index, dir] : NumberedDirs(FindDirectory(storage, "program"))) {
        dirs.push_back(std::move(dir));
    }
    return dirs;
}

bool HasDirectory(const fs::path& parent, std::string_view name) {
    return !FindDirectory(parent, name).empty();
}

std::vector<u8> ReadFile(const fs::path& path, std::size_t limit) {
    std::ifstream in(path, std::ios::binary);
    std::vector<u8> data;
    if (!in) {
        return data;
    }
    data.resize(limit);
    in.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(limit));
    data.resize(static_cast<std::size_t>(in.gcount()));
    return data;
}

u64 ReadLE(const std::vector<u8>& data, std::size_t offset, std::size_t bytes) {
    u64 value = 0;
    for (std::size_t i = 0; i < bytes; ++i) {
        value |= static_cast<u64>(data[offset + i]) << (8 * i);
    }
    return value;
}

struct Npdm {
    u64 program_id;
    bool switch2;
};

std::optional<Npdm> ReadNpdm(const fs::path& path) {
    const auto data = ReadFile(path, 1 << 20);
    const auto magic_at = [&](u64 offset, std::string_view magic) {
        return offset + magic.size() <= data.size() &&
               std::equal(magic.begin(), magic.end(), data.begin() + offset);
    };
    if (data.size() < 0x80 || !magic_at(0, "META")) {
        return std::nullopt;
    }
    const u64 aci = ReadLE(data, 0x70, 4);
    const u64 acid = ReadLE(data, 0x78, 4);
    if (!magic_at(aci, "ACI0") || aci + 0x18 > data.size()) {
        return std::nullopt;
    }
    const bool switch1 = magic_at(acid + 0x200, "ACID");
    if (!switch1 && !magic_at(acid + 0x300, "ACID")) {
        return std::nullopt;
    }
    return Npdm{ReadLE(data, aci + 0x10, 8), !switch1};
}

struct Nacp {
    std::string version;
    u64 save_data_owner_id;
};

std::optional<Nacp> ReadNacp(const fs::path& path) {
    const auto data = ReadFile(path, sizeof(FileSys::RawNACP));
    if (data.size() != sizeof(FileSys::RawNACP)) {
        return std::nullopt;
    }
    FileSys::RawNACP raw;
    std::memcpy(&raw, data.data(), sizeof(raw));
    const auto& version = raw.version_string;
    const std::string version_string(version.begin(),
                                     std::find(version.begin(), version.end(), '\0'));
    return Nacp{version_string, raw.save_data_owner_id};
}

class ManifestBuilder {
public:
    explicit ManifestBuilder(const fs::path& root_) : root{root_} {}

    std::string Build(std::string& error) {
        const auto base = FindDirectory(root, "base");
        const auto updates = NumberedDirs(FindDirectory(root, "updates"));
        const auto addons = FindAddons();
        const bool program_folders =
            !ProgramDirs(base).empty() ||
            std::ranges::any_of(updates, [](const auto& u) { return !ProgramDirs(u.second).empty(); });
        const bool nested_addons = std::ranges::any_of(addons, [](const Addon& a) {
            return a.nested;
        });
        if (!program_folders && !nested_addons) {
            return {};
        }
        if (base.empty() && updates.empty()) {
            error = "the dump keeps its game outside base/ and updates/";
            return {};
        }

        for (const auto& dir : SnapshotDirs(base)) {
            if (!AddProgramSnapshot(dir, 0, true, error)) {
                return {};
            }
        }
        for (const auto& [version, storage] : updates) {
            for (const auto& dir : SnapshotDirs(storage)) {
                if (!AddProgramSnapshot(dir, version, false, error)) {
                    return {};
                }
            }
        }
        if (programs.empty()) {
            error = "no program with an exefs/main.npdm was found";
            return {};
        }

        const auto primary =
            std::ranges::find_if(programs, [](const auto& p) { return p.second.switch2; });
        const u64 primary_id =
            primary != programs.end() ? primary->first : programs.begin()->first;
        const char* platform = programs[primary_id].switch2 ? "switch2" : "switch1";
        u64 application = programs[primary_id].save_data_owner;
        for (const auto& [id, program] : programs) {
            if (application == 0) {
                application = program.save_data_owner;
            }
        }
        if (application == 0) {
            application = primary_id;
        }

        std::string out = "NXIMPORT\t1\n";
        for (const auto& [id, program] : programs) {
            const char* role = id == primary_id ? "primary" : "auxiliary";
            const char* profile = program.switch2 ? "meta-acid3072-v1" : "meta-acid2048-v1";
            for (const auto& snapshot : program.snapshots) {
                const char* type = snapshot.base               ? "base"
                                   : program.has_base          ? "update"
                                                               : "standalone-update";
                out += fmt::format("snapshot\t{}\t{}\t{}\t{:016x}\t{:016x}\t{}\t{}\t{}\tcomplete\t"
                                   "materialized-v1\t{}\n",
                                   snapshot.key, Relative(snapshot.dir), platform, application, id,
                                   role, type, snapshot.version, profile);
                if (!snapshot.base && program.has_base) {
                    out += fmt::format("dependency\t{}\trequired-base\t{}\n", snapshot.key,
                                       program.snapshots.front().key);
                }
                if (!Describe(out, snapshot.key, snapshot.dir, true, error)) {
                    return {};
                }
            }
        }
        for (const auto& addon : addons) {
            const auto key = fmt::format("dlc-{:016x}-{}", addon.title_id, addon.version);
            out += fmt::format("snapshot\t{}\t{}\t{}\t{:016x}\t-\tnone\tdlc\t{}\tcomplete\t"
                               "materialized-v1\tnone\n",
                               key, Relative(addon.dir), platform, application, addon.version);
            out += fmt::format("addon\t{}\t{:016x}\n", key, addon.title_id);
            if (!Describe(out, key, addon.dir, false, error)) {
                return {};
            }
        }
        return out;
    }

private:
    struct Snapshot {
        std::string key;
        fs::path dir;
        u64 version;
        bool base;
    };
    struct Program {
        bool switch2{};
        bool has_base{};
        u64 save_data_owner{};
        std::vector<Snapshot> snapshots;
    };
    struct Addon {
        u64 title_id;
        u64 version;
        fs::path dir;
        bool nested;
    };

    static std::vector<fs::path> SnapshotDirs(const fs::path& storage) {
        auto dirs = ProgramDirs(storage);
        if (dirs.empty() && (HasDirectory(storage, "exefs") || HasDirectory(storage, "romfs"))) {
            dirs.push_back(storage);
        }
        return dirs;
    }

    std::vector<Addon> FindAddons() const {
        std::vector<Addon> addons;
        const auto dlc = FindDirectory(root, "dlc");
        std::error_code ec;
        for (fs::directory_iterator it(dlc, ec), end; !ec && !dlc.empty() && it != end;
             it.increment(ec)) {
            const auto name = Utf8(it->path().filename());
            const auto title_id = name.size() == 16 ? ParseNumber(name, 16) : std::nullopt;
            if (!title_id) {
                continue;
            }
            for (const auto& [number, content] : NumberedDirs(it->path())) {
                if (HasDirectory(content, "romfs")) {
                    addons.push_back({*title_id, number, content, false});
                    continue;
                }
                std::vector<std::pair<u64, fs::path>> storages =
                    NumberedDirs(FindDirectory(content, "updates"));
                std::ranges::reverse(storages);
                storages.emplace_back(number, FindDirectory(content, "base"));
                for (const auto& [version, storage] : storages) {
                    auto dir = HasDirectory(storage, "romfs") ? storage : fs::path{};
                    if (dir.empty()) {
                        const auto program_dirs = ProgramDirs(storage);
                        if (!program_dirs.empty() &&
                            HasDirectory(program_dirs.front(), "romfs")) {
                            dir = program_dirs.front();
                        }
                    }
                    if (!dir.empty()) {
                        addons.push_back({*title_id, version, dir, true});
                        break;
                    }
                }
            }
        }
        return addons;
    }

    bool AddProgramSnapshot(const fs::path& dir, u64 version, bool base, std::string& error) {
        const auto exefs = FindDirectory(dir, "exefs");
        const auto npdm = exefs.empty() ? std::nullopt : ReadNpdm(exefs / "main.npdm");
        if (!npdm) {
            error = "no valid exefs/main.npdm in " + Relative(dir);
            return false;
        }
        auto& program = programs[npdm->program_id];
        program.switch2 = npdm->switch2;
        program.has_base |= base;
        if (const auto nacp = ReadNacp(FindDirectory(dir, "control") / "control.nacp");
            nacp && nacp->save_data_owner_id != 0) {
            program.save_data_owner = nacp->save_data_owner_id;
        }
        const auto key = base ? fmt::format("p{:016x}-base", npdm->program_id)
                              : fmt::format("p{:016x}-{}", npdm->program_id, version);
        program.snapshots.push_back({key, dir, version, base});
        return true;
    }

    bool Describe(std::string& out, const std::string& key, const fs::path& dir, bool executable,
                  std::string& error) const {
        std::error_code ec;
        std::vector<fs::path> entries;
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            entries.push_back(it->path());
        }
        std::ranges::sort(entries);
        for (const auto& entry : entries) {
            const auto name = Utf8(entry.filename());
            std::error_code type_ec;
            if (fs::is_directory(entry, type_ec)) {
                const auto lower = Lower(name);
                if (lower != "exefs" && lower != "romfs") {
                    out += fmt::format("data-view\t{}\t{}\n", key, name);
                }
            } else if (name != ".listing") {
                error = "nxformat takes no loose files beside exefs/ and romfs/: " +
                        Relative(entry);
                return false;
            }
        }
        const auto control = FindDirectory(dir, "control");
        if (executable && !control.empty()) {
            const auto nacp_path = control / "control.nacp";
            if (const auto nacp = ReadNacp(nacp_path)) {
                out += fmt::format("nacp\t{}\t{}\n", key, Relative(nacp_path));
                if (!nacp->version.empty()) {
                    out += fmt::format("display-version\t{}\t{}\n", key, nacp->version);
                }
            }
            constexpr std::size_t NativeLanguages = 16;
            for (std::size_t i = 0; i < NativeLanguages; ++i) {
                const auto icon =
                    control / fmt::format("icon_{}.dat", FileSys::LANGUAGE_NAMES[i]);
                if (std::error_code type_ec; fs::is_regular_file(icon, type_ec)) {
                    out += fmt::format("icon\t{}\t{}\t{}\n", key, FileSys::LANGUAGE_NAMES[i],
                                       Relative(icon));
                }
            }
        }
        std::vector<fs::path> listings;
        for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end;
             it.increment(ec)) {
            if (std::error_code type_ec;
                it->path().filename() == ".listing" && it->is_regular_file(type_ec)) {
                listings.push_back(it->path());
            }
        }
        std::ranges::sort(listings);
        for (const auto& listing : listings) {
            out += fmt::format("exclude\t{}\t{}\n", key, Utf8(listing.lexically_relative(dir)));
        }
        return true;
    }

    std::string Relative(const fs::path& path) const {
        return Utf8(path.lexically_relative(root));
    }

    fs::path root;
    std::map<u64, Program> programs;
};

}

std::string TreeImportManifest(const std::filesystem::path& dump_root, std::string& error) {
    error.clear();
    try {
        return ManifestBuilder{dump_root}.Build(error);
    } catch (const std::exception& e) {
        error = e.what();
        return {};
    }
}

}
