// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <vector>

#include "core/file_sys/vfs/vfs_types.h"

namespace FileSys {

VirtualFile OpenDecryptedNca(VirtualFile nca, std::string& error);

VirtualFile OpenDecryptedPackage(VirtualFile package, std::string& error);

VirtualFile OpenDecryptedGamecard(VirtualFile image, std::string& error);

VirtualFile BuildPartitionFile(std::string name, const std::vector<VirtualFile>& files);

VirtualFile BuildAddOnContentNca(u64 title_id, VirtualFile romfs);

}
