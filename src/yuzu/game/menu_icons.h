// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QIcon>

namespace MenuIcons {

enum class Glyph {
    StarOutline,
    StarFilled,
    Play,
    Configure,
    Folder,
    SaveData,
    ModData,
    PipelineCache,
    Sparkles,
    Trash,
    Clock,
    Dump,
    Verify,
    Copy,
    Convert,
    Shortcut,
    Pencil,
    Info,
    Archive,
};

QIcon Make(Glyph glyph);

}
