// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <variant>
#include "common/common_types.h"

#include "dynarmic/ir/cond.h"
#include "dynarmic/ir/location_descriptor.h"

namespace Dynarmic::IR {
namespace Term {

struct ReturnToDispatch {};

struct LinkBlock {
    explicit LinkBlock(const LocationDescriptor& next_) : next(next_) {}
    LocationDescriptor next;
};

struct LinkBlockFast {
    explicit LinkBlockFast(const LocationDescriptor& next_) : next(next_) {}
    LocationDescriptor next;
};

struct PopRSBHint {};

struct FastDispatchHint {};

struct If;
struct CheckBit;
struct CheckHalt;

using LeafTerminal = std::variant<
    std::monostate,
    ReturnToDispatch,
    LinkBlock,
    LinkBlockFast,
    PopRSBHint,
    FastDispatchHint
>;

using Terminal = std::variant<
    std::monostate,
    LeafTerminal,
    If,
    CheckBit,
    CheckHalt
>;

struct If {
    explicit If(Cond if_, LeafTerminal then_, LeafTerminal else_) : if_(if_), then_(std::move(then_)), else_(std::move(else_)) {}
    Cond if_;
    LeafTerminal then_;
    LeafTerminal else_;
};

struct CheckBit {
    explicit CheckBit(LeafTerminal then_, LeafTerminal else_) : then_(std::move(then_)), else_(std::move(else_)) {}
    LeafTerminal then_;
    LeafTerminal else_;
};

struct CheckHalt {
    explicit CheckHalt(LeafTerminal else_) : else_(std::move(else_)) {}
    LeafTerminal else_;
};

}

}
