// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2020 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include "common/common_types.h"

namespace Dynarmic::IR {
enum class Cond;
}

namespace Dynarmic::A32 {

class IREmitter;
struct TranslatorVisitor;

enum class ConditionalState {
    None,
    Break,
    Translating,
    Trailing,
};

bool CondCanContinue(const ConditionalState cond_state, const A32::IREmitter& ir);
bool IsConditionPassed(TranslatorVisitor& v, IR::Cond cond);

}
