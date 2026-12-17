// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "core/file_sys/vfs/vfs.h"

namespace FileSys {

VirtualDir ExtractRomFS(VirtualFile file);

VirtualFile CreateRomFS(VirtualDir dir, VirtualDir ext = nullptr);

}
