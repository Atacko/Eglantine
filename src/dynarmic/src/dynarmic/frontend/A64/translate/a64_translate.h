// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */
#pragma once

#include <functional>
#include <optional>

#include "common/common_types.h"

namespace Dynarmic {

namespace IR {
class Block;
}

namespace A64 {

class LocationDescriptor;

using MemoryReadCodeFuncType = std::function<std::optional<u32>(u64 vaddr)>;

struct TranslationOptions {
    bool define_unpredictable_behaviour = false;

    bool wall_clock_cntpct = false;

    bool hook_hint_instructions = true;
};

void Translate(IR::Block& block, LocationDescriptor descriptor, MemoryReadCodeFuncType memory_read_code, TranslationOptions options);

bool TranslateSingleInstruction(IR::Block& block, LocationDescriptor descriptor, u32 instruction);

}
}
