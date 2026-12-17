// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>
#include <string>
#include "common/common_types.h"
#include "core/file_sys/control_metadata.h"
#include "core/file_sys/program_metadata.h"
#include "core/loader/loader.h"

namespace Core {
class System;
}

namespace Loader {

class AppLoader_DeconstructedRomDirectory final : public AppLoader {
public:
    enum class ExeFSPatching { None, ModsOnly, UpdatesAndMods };

    explicit AppLoader_DeconstructedRomDirectory(
        FileSys::VirtualFile main_file, ExeFSPatching patching_ = ExeFSPatching::None);
    explicit AppLoader_DeconstructedRomDirectory(
        FileSys::VirtualDir directory, ExeFSPatching patching_ = ExeFSPatching::None);

    static FileType IdentifyType(const FileSys::VirtualFile& dir_file);

    FileType GetFileType() const override {
        return IdentifyType(file);
    }

    LoadResult Load(Kernel::KProcess& process, Core::System& system) override;

    ResultStatus ReadRomFS(FileSys::VirtualFile& out_dir) override;
    ResultStatus ReadProgramIds(std::vector<u64>& out_program_ids) override;
    ResultStatus ReadProgramRomFS(u64 program_id, FileSys::VirtualFile& out_file) override;
    ResultStatus ReadIcon(std::vector<u8>& out_buffer) override;
    ResultStatus ReadProgramId(u64& out_program_id) override;
    ResultStatus ReadTitle(std::string& title) override;
    ResultStatus ReadControlData(FileSys::NACP& control) override;
    ResultStatus ReadDisplayVersion(std::string& version) override;
    bool IsRomFSUpdatable() const override;

    ResultStatus ReadNSOModules(Modules& out_modules) override;

private:
    const FileSys::VirtualFile& LooseRomFS();

    FileSys::ProgramMetadata metadata;
    FileSys::VirtualFile romfs;
    FileSys::VirtualDir romfs_exefs_dir;
    bool romfs_resolved{};
    FileSys::VirtualDir dir;

    std::vector<u8> icon_data;
    std::string name;
    std::optional<FileSys::NACP> control;
    std::string romfs_version;
    u64 title_id{};
    ExeFSPatching patching;

    FileSys::VirtualDir dump_root;
    std::vector<std::pair<u64, FileSys::VirtualDir>> dump_programs;

    Modules modules;
};

}
