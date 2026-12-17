// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */
#pragma once

#include "common/common_types.h"

#include "dynarmic/interface/A32/arch_version.h"

namespace Dynarmic::IR {
class Block;
}

namespace Dynarmic::A32 {

class LocationDescriptor;
struct TranslateCallbacks;

struct TranslationOptions {
    ArchVersion arch_version;

    bool define_unpredictable_behaviour = false;

    bool hook_hint_instructions = true;
};

void Translate(IR::Block& block, LocationDescriptor descriptor, TranslateCallbacks* tcb, const TranslationOptions& options);

bool TranslateSingleInstruction(IR::Block& block, LocationDescriptor descriptor, u32 instruction);

}
