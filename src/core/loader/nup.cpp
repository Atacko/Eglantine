// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/loader/nup.h"

#include <algorithm>
#include <cstring>

#include "common/logging.h"
#include "common/string_util.h"
#include "core/core.h"
#include "core/file_sys/nup_container.h"
#include "core/file_sys/common_funcs.h"
#include "core/file_sys/control_metadata.h"
#include "core/file_sys/patch_manager.h"
#include "core/file_sys/romfs.h"
#include "core/file_sys/romfs_factory.h"
#include "core/file_sys/vfs/vfs_vector.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/service/filesystem/filesystem.h"
#include "core/loader/deconstructed_rom_directory.h"

namespace Loader {

namespace {

using FileSys::NupContainer;

// NACP stores 16 uncompressed language entries; map BCP-47 tags onto them.
struct LanguageSlot {
    std::string_view tag;
    std::size_t index;
};

constexpr std::array<LanguageSlot, 18> LanguageSlots{{
    {"en-us", 0},   {"en-gb", 1},  {"ja", 2},     {"fr", 3},     {"de", 4},
    {"es-419", 5},  {"es", 6},     {"it", 7},     {"nl", 8},     {"fr-ca", 9},
    {"pt", 10},     {"ru", 11},    {"ko", 12},    {"zh-hant", 13}, {"zh-hans", 14},
    {"pt-br", 15},  {"pl", 16},    {"th", 17},
}};

void CopyNameToEntry(FileSys::LanguageEntry& entry, std::string_view name) {
    const std::size_t length = std::min(name.size(), entry.application_name.size() - 1);
    std::memcpy(entry.application_name.data(), name.data(), length);
    entry.application_name[length] = '\0';
}

void CopyDeveloperToEntry(FileSys::LanguageEntry& entry, std::string_view developer) {
    const std::size_t length = std::min(developer.size(), entry.developer_name.size() - 1);
    std::memcpy(entry.developer_name.data(), developer.data(), length);
    entry.developer_name[length] = '\0';
}

std::unique_ptr<FileSys::NACP> BuildNacp(const NupContainer::PackageInfo& base,
                                         const std::string& version) {
    if (!base.nacp.empty()) {
        return std::make_unique<FileSys::NACP>(
            std::make_shared<FileSys::VectorVfsFile>(base.nacp, "control.nacp"));
    }
    // A package without a title name is still named after the dump it was made from.
    const std::string& effective_title =
        !base.title_name.empty() ? base.title_name : base.source_dump;
    if (effective_title.empty() && base.localized_titles.empty() && base.publisher.empty() &&
        version.empty()) {
        return nullptr;
    }
    auto nacp = std::make_unique<FileSys::NACP>();
    nacp->raw.supported_languages = static_cast<FileSys::SupportedLanguage>(0x3FFFF);

    for (const auto& [lang, name] : base.localized_titles) {
        for (const auto& slot : LanguageSlots) {
            // The uncompressed RawNACP only stores 16 entries; Polish/Thai exist
            // only in the compressed format, so they fall back to the default.
            if (slot.index < 16 && slot.tag == lang) {
                CopyNameToEntry(nacp->raw.language_entries.language_entries[slot.index], name);
            }
        }
    }
    // Slot 0 is en-us; an exact en-us localized title wins over the default title (SPEC 5.1).
    auto& english = nacp->raw.language_entries.language_entries[0];
    if (!effective_title.empty() && english.application_name[0] == '\0') {
        CopyNameToEntry(english, effective_title);
    }
    if (!base.publisher.empty()) {
        CopyDeveloperToEntry(nacp->raw.language_entries.language_entries[0], base.publisher);
    }
    if (!base.publisher.empty()) {
        auto& entry = nacp->raw.language_entries.language_entries[0];
        const std::size_t length =
            std::min(base.publisher.size(), entry.developer_name.size() - 1);
        std::memcpy(entry.developer_name.data(), base.publisher.data(), length);
        entry.developer_name[length] = '\0';
    }
    if (!version.empty()) {
        const std::size_t length = std::min(version.size(), nacp->raw.version_string.size() - 1);
        std::memcpy(nacp->raw.version_string.data(), version.data(), length);
        nacp->raw.version_string[length] = '\0';
    }
    nacp->raw.save_data_owner_id = base.title_id;

    nacp->language_entries.resize(16);
    std::memcpy(nacp->language_entries.data(), nacp->raw.language_entries.language_entries.data(),
                sizeof(nacp->raw.language_entries.language_entries));
    return nacp;
}

std::string DecodeVersion(u32 version) {
    if (version == 0) {
        return {};
    }
    return fmt::format("{}.{}.{}", version >> 16, (version >> 8) & 0xFF, version & 0xFF);
}

} // namespace

AppLoader_NUP::AppLoader_NUP(FileSys::VirtualFile file_, std::size_t requested_program_index)
    : AppLoader(std::move(file_)), nup(std::make_unique<NupContainer>(file)) {
    if (nup->GetStatus() != ResultStatus::Success) {
        return;
    }

    // Multi-program containers (SPEC §3.1.2) hold one base per program.
    const auto launch = nup->FindLaunchProgram(requested_program_index);
    const auto base_index = nup->FindBasePackage(launch);
    const auto update_index = nup->FindBestUpdatePackage(launch);

    // The program comes from the base package; a standalone update container
    // (SPEC §4.1.2) carries a complete patched tree and boots on its own.
    std::optional<std::size_t> program_index;
    std::optional<std::size_t> exefs_index;
    if (base_index && nup->GetExeFSDir(*base_index) != nullptr) {
        program_index = base_index;
        exefs_index = update_index && nup->GetExeFSDir(*update_index) != nullptr
                          ? update_index
                          : base_index;
    } else if (update_index && nup->GetExeFSDir(*update_index) != nullptr) {
        LOG_INFO(Loader,
                 "NUP container is a standalone update; booting the update program directly");
        program_index = update_index;
        exefs_index = update_index;
    }
    if (!program_index || !exefs_index) {
        LOG_ERROR(Loader, "NUP container has no package with a usable ExeFS");
        return;
    }

    const auto& program = nup->GetPackages()[*program_index];
    base_title_id = program.title_id;

    // Title metadata lives on the base package (SPEC §5.1), which can still carry it when its
    // ExeFS is empty and the program boots from the update. Take each field from the base when
    // present, otherwise keep the program package's.
    NupContainer::PackageInfo metadata = program;
    if (base_index && *base_index != *program_index) {
        const auto& base = nup->GetPackages()[*base_index];
        if (!base.title_name.empty()) {
            metadata.title_name = base.title_name;
        }
        if (!base.publisher.empty()) {
            metadata.publisher = base.publisher;
        }
        if (!base.source_dump.empty()) {
            metadata.source_dump = base.source_dump;
        }
        if (!base.nacp.empty()) {
            metadata.nacp = base.nacp;
        }
        for (const auto& entry : base.localized_titles) {
            const auto same = std::ranges::find(metadata.localized_titles, entry.first,
                                                &std::pair<std::string, std::string>::first);
            if (same == metadata.localized_titles.end()) {
                metadata.localized_titles.push_back(entry);
            } else {
                *same = entry;
            }
        }
        // A package's default and localized icons are one set, so they come from one package.
        if (!base.icon.empty() || !base.localized_icons.empty()) {
            metadata.icon = base.icon;
            metadata.localized_icons = base.localized_icons;
        }
    }
    has_program = true;

    const auto exefs = nup->GetExeFSDir(*exefs_index);
    if (exefs == nullptr || exefs->GetFile("main") == nullptr ||
        exefs->GetFile("main.npdm") == nullptr) {
        LOG_ERROR(Loader, "NUP package has no usable ExeFS");
        return;
    }
    secondary_loader = std::make_unique<AppLoader_DeconstructedRomDirectory>(
            exefs, AppLoader_DeconstructedRomDirectory::ExeFSPatching::UpdatesAndMods);

    if (update_index) {
        const auto& update = nup->GetPackages()[*update_index];
        display_version = update.display_version.empty() ? DecodeVersion(update.version)
                                                         : update.display_version;
    } else {
        display_version = program.display_version.empty() ? DecodeVersion(program.version)
                                                          : program.display_version;
    }
    nacp_file = BuildNacp(metadata, display_version);
    title_override = metadata.title_name;
    if (!metadata.icon.empty()) {
        icon_file = std::make_shared<FileSys::VectorVfsFile>(metadata.icon, "icon.dat");
    } else {
        for (const auto& [lang, icon] : metadata.localized_icons) {
            if (lang == "en-us") {
                icon_file = std::make_shared<FileSys::VectorVfsFile>(icon, "icon_" + lang + ".dat");
            }
        }
        if (icon_file == nullptr && !metadata.localized_icons.empty()) {
            icon_file = std::make_shared<FileSys::VectorVfsFile>(
                metadata.localized_icons.front().second, "icon.dat");
        }
    }
}

AppLoader_NUP::~AppLoader_NUP() = default;

FileType AppLoader_NUP::IdentifyType(const FileSys::VirtualFile& nup_file) {
    return FileSys::NupContainer::IsNupFile(nup_file) ? FileType::NUP : FileType::Error;
}

AppLoader::LoadResult AppLoader_NUP::Load(Kernel::KProcess& process, Core::System& system) {
    if (is_loaded) {
        return {ResultStatus::ErrorAlreadyLoaded, {}};
    }
    if (nup->GetStatus() != ResultStatus::Success) {
        return {nup->GetStatus(), {}};
    }
    if (!has_program || secondary_loader == nullptr) {
        return {ResultStatus::ErrorNUPNoBasePackage, {}};
    }

    const auto result = secondary_loader->Load(process, system);
    if (result.first != ResultStatus::Success) {
        return result;
    }

    // Publish only after loading succeeds, before the guest can enumerate content.
    // Switch 2 edition programs can retain their Switch 1 application's DLC IDs.
    FileSys::SetLooseAOC(nup->GetAddonRomFS(AddonApplicationId(), AlternateAddonApplicationId()),
                        base_title_id);

    system.GetFileSystemController().RegisterProcess(
        process.GetProcessId(), base_title_id,
        std::make_shared<FileSys::RomFSFactory>(*this, system.GetContentProvider(),
                                                system.GetFileSystemController()));

    is_loaded = true;
    return result;
}

ResultStatus AppLoader_NUP::VerifyIntegrity(
    std::function<bool(size_t, size_t)> progress_callback) {
    if (nup->GetStatus() != ResultStatus::Success) {
        return nup->GetStatus();
    }
    return nup->VerifyIntegrity(std::move(progress_callback));
}

ResultStatus AppLoader_NUP::ReadRomFS(FileSys::VirtualFile& out_file) {
    if (!has_program) {
        return ResultStatus::ErrorNotInitialized;
    }
    return ReadProgramRomFS(base_title_id, out_file);
}

ResultStatus AppLoader_NUP::ReadProgramRomFS(u64 program_id, FileSys::VirtualFile& out_file) {
    if (nup->GetStatus() != ResultStatus::Success) {
        return nup->GetStatus();
    }
    const auto program_ids = nup->GetProgramIds();
    if (program_id != base_title_id && std::ranges::find(program_ids, program_id) ==
                                           program_ids.end()) {
        return ResultStatus::ErrorNoRomFS;
    }
    // A standalone update carries the complete merged tree; a base+update pair
    // overlays the update onto the base (SPEC §4.1.4).
    const auto merged = nup->GetProgramRomFSDir(program_id);
    if (merged == nullptr) {
        return ResultStatus::ErrorNoRomFS;
    }
    out_file = FileSys::CreateRomFS(merged);
    if (out_file == nullptr) {
        return ResultStatus::ErrorNoRomFS;
    }
    return ResultStatus::Success;
}

bool AppLoader_NUP::IsRomFSUpdatable() const {
    // The update is already merged into the exposed RomFS.
    return false;
}

ResultStatus AppLoader_NUP::ReadProgramId(u64& out_program_id) {
    if (!has_program) {
        return ResultStatus::ErrorNotInitialized;
    }
    out_program_id = base_title_id;
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadProgramIds(std::vector<u64>& out_program_ids) {
    if (!has_program) {
        return ResultStatus::ErrorNotInitialized;
    }
    out_program_ids.push_back(base_title_id);
    for (const u64 id : nup->GetProgramIds()) {
        if (id != base_title_id) {
            out_program_ids.push_back(id);
        }
    }
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadIcon(std::vector<u8>& buffer) {
    if (icon_file == nullptr) {
        return ResultStatus::ErrorNoIcon;
    }
    buffer = icon_file->ReadAllBytes();
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadTitle(std::string& title) {
    if (nacp_file == nullptr) {
        return ResultStatus::ErrorNoControl;
    }
    title = title_override.empty() ? nacp_file->GetApplicationName() : title_override;
    if (title.empty()) {
        return ResultStatus::ErrorNoControl;
    }
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadDisplayVersion(std::string& version) {
    if (nacp_file == nullptr) {
        return ResultStatus::ErrorNoControl;
    }
    // Keep authentic control bytes intact while honoring the selected update and UI overrides.
    version = display_version.empty() ? nacp_file->GetVersionString() : display_version;
    return ResultStatus::Success;
}

u64 AppLoader_NUP::AddonApplicationId() const {
    return nacp_file && nacp_file->GetDLCBaseTitleId() != 0
               ? FileSys::GetBaseTitleID(nacp_file->GetDLCBaseTitleId())
               : base_title_id;
}

u64 AppLoader_NUP::AlternateAddonApplicationId() const {
    const u64 native_base = FileSys::GetBaseTitleID(base_title_id);
    const u64 legacy_base = FileSys::GetSwitch1ApplicationID(native_base);
    if (native_base == legacy_base || (base_title_id & 0xF) == 0) {
        return 0;
    }

    const u64 preferred = FileSys::GetBaseTitleID(AddonApplicationId());
    if (preferred == native_base) {
        return legacy_base;
    }
    return preferred == legacy_base ? native_base : 0;
}

ResultStatus AppLoader_NUP::ReadAddOnContent(std::vector<std::pair<u64, u32>>& out_content) {
    if (nup->GetStatus() != ResultStatus::Success) {
        return nup->GetStatus();
    }
    if (!has_program) {
        return ResultStatus::ErrorNotInitialized;
    }
    for (const auto& package :
         nup->GetAddonPackages(AddonApplicationId(), AlternateAddonApplicationId())) {
        out_content.emplace_back(package.title_id, package.version);
    }
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadControlData(FileSys::NACP& control) {
    if (nacp_file == nullptr) {
        return ResultStatus::ErrorNoControl;
    }
    control = *nacp_file;
    return ResultStatus::Success;
}

ResultStatus AppLoader_NUP::ReadNSOModules(Modules& modules) {
    if (secondary_loader == nullptr) {
        return ResultStatus::ErrorNotInitialized;
    }
    return secondary_loader->ReadNSOModules(modules);
}

} // namespace Loader
