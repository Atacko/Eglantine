// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <string>
#include <vector>

#include "core/loader/loader.h"

namespace FileSys {
class ContentProviderUnion;
class ManualContentProvider;
class NACP;
}

namespace Loader {

class AppLoader_NX final : public AppLoader {
public:
    AppLoader_NX(Core::System& system, FileSys::VirtualFile file_, u64 program_id = 0,
                 std::size_t program_index = 0);
    ~AppLoader_NX() override;

    static FileType IdentifyType(const FileSys::VirtualFile& nx_file);
    static bool IsBootable(const FileSys::VirtualFile& nx_file);
    static u8 ReadPlatform(const FileSys::VirtualFile& nx_file, u64 program_id);

    FileType GetFileType() const override {
        return FileType::NX;
    }

    LoadResult Load(Kernel::KProcess& process, Core::System& system) override;
    ResultStatus VerifyIntegrity(std::function<bool(size_t, size_t)> progress_callback) override;

    ResultStatus ReadRomFS(FileSys::VirtualFile& out_file) override;
    ResultStatus ReadProgramRomFS(u64 program_id, FileSys::VirtualFile& out_file) override;
    ResultStatus ReadUpdateRaw(FileSys::VirtualFile& out_file) override;
    bool IsRomFSUpdatable() const override;
    ResultStatus ReadProgramId(u64& out_program_id) override;
    ResultStatus ReadProgramIds(std::vector<u64>& out_program_ids) override;
    ResultStatus ReadIcon(std::vector<u8>& buffer) override;
    ResultStatus ReadOriginalIcon(u64 application_id, std::vector<u8>& buffer) const;
    ResultStatus ReadTitle(std::string& title) override;
    ResultStatus ReadPublisher(std::string& publisher) const;
    ResultStatus ReadControlData(FileSys::NACP& control) override;
    ResultStatus ReadDisplayVersion(std::string& version) override;
    ResultStatus ReadNSOModules(Modules& modules) override;

    ResultStatus ReadPatchedRomFS(FileSys::VirtualFile& out_file);

    static FileSys::ContentProviderUnion ContentForGame(
        const FileSys::ContentProviderUnion& provider, const AppLoader* loader);

private:
    std::shared_ptr<FileSys::ManualContentProvider> CreateArchiveContent() const;
    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
