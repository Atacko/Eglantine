// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <initializer_list>
#include <memory>
#include <optional>
#include <string>

#include <boost/container/container_fwd.hpp>
#include <boost/container/static_vector.hpp>
#include <boost/container/stable_vector.hpp>
#include "dynarmic/mcl/intrusive_list.hpp"
#include "common/common_types.h"

#include "dynarmic/ir/location_descriptor.h"
#include "dynarmic/ir/microinstruction.h"
#include "dynarmic/ir/terminal.h"
#include "dynarmic/ir/value.h"

namespace Dynarmic::IR {

enum class Cond;
enum class Opcode;

class alignas(4096) Block final {
public:
    using instruction_list_type = mcl::intrusive_list<Inst>;
    using size_type = instruction_list_type::size_type;
    using iterator = instruction_list_type::iterator;
    using const_iterator = instruction_list_type::const_iterator;
    using reverse_iterator = instruction_list_type::reverse_iterator;
    using const_reverse_iterator = instruction_list_type::const_reverse_iterator;

    Block(LocationDescriptor location) noexcept;
    ~Block() = default;
    Block(const Block&) = delete;
    Block& operator=(const Block&) = delete;
    Block(Block&&) = default;
    Block& operator=(Block&&) = default;

    inline iterator AppendNewInst(const Opcode opcode, const std::initializer_list<IR::Value> args) noexcept {
        return PrependNewInst(instructions.end(), opcode, args);
    }
    iterator PrependNewInst(iterator insertion_point, Opcode op, std::initializer_list<Value> args) noexcept;
    void Reset(LocationDescriptor location_) noexcept;

    inline instruction_list_type& Instructions() noexcept {
        return instructions;
    }
    inline const instruction_list_type& Instructions() const noexcept {
        return instructions;
    }

    inline LocationDescriptor Location() const noexcept {
        return location;
    }
    inline LocationDescriptor EndLocation() const noexcept {
        return end_location;
    }
    inline void SetEndLocation(const LocationDescriptor& descriptor) noexcept {
        end_location = descriptor;
    }

    inline Cond GetCondition() const noexcept {
        return cond;
    }
    inline void SetCondition(Cond condition) noexcept {
        cond = condition;
    }

    inline LocationDescriptor ConditionFailedLocation() const noexcept {
        return *cond_failed;
    }
    inline void SetConditionFailedLocation(LocationDescriptor fail_location) noexcept {
        cond_failed = fail_location;
    }
    inline bool HasConditionFailedLocation() const noexcept {
        return cond_failed.has_value();
    }

    inline size_t& ConditionFailedCycleCount() noexcept {
        return cond_failed_cycle_count;
    }
    inline const size_t& ConditionFailedCycleCount() const noexcept {
        return cond_failed_cycle_count;
    }

    inline Term::Terminal GetTerminal() const noexcept {
        return terminal;
    }
    inline void SetTerminal(Term::Terminal term) noexcept {
        ASSERT(!HasTerminal() && "Terminal has already been set.");
        terminal = std::move(term);
    }
    inline void ReplaceTerminal(Term::Terminal term) noexcept {
        ASSERT(HasTerminal() && "Terminal has not been set.");
        terminal = std::move(term);
    }
    inline bool HasTerminal() const noexcept {
        return !std::holds_alternative<std::monostate>(terminal);
    }

    inline size_t& CycleCount() noexcept {
        return cycle_count;
    }
    inline const size_t& CycleCount() const noexcept {
        return cycle_count;
    }

    boost::container::static_vector<Inst, 30> inlined_inst;
    instruction_list_type instructions;
    boost::container::stable_vector<boost::container::static_vector<Inst, 32>> pooled_inst;
    std::optional<LocationDescriptor> cond_failed = {};
    LocationDescriptor location;
    LocationDescriptor end_location;
    Cond cond = Cond::AL;
    Term::Terminal terminal = std::monostate{};
    size_t cond_failed_cycle_count = 0;
    size_t cycle_count = 0;
};
static_assert(sizeof(Block) == 4096);

std::string DumpBlock(const IR::Block& block) noexcept;

}
