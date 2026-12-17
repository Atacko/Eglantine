// SPDX-FileCopyrightText: Copyright 2025 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "dynarmic/interface/A32/config.h"
#include "dynarmic/interface/halt_reason.h"

namespace Dynarmic {
namespace A32 {

class Jit final {
public:
    explicit Jit(UserConfig conf);
    ~Jit();

    HaltReason Run();

    HaltReason Step();

    void ClearCache();

    void InvalidateCacheRange(std::uint32_t start_address, std::size_t length);

    void Reset();

    void HaltExecution(HaltReason hr = HaltReason::UserDefined1);

    void ClearHalt(HaltReason hr = HaltReason::UserDefined1);

    std::array<std::uint32_t, 16>& Regs();
    const std::array<std::uint32_t, 16>& Regs() const;
    std::array<std::uint32_t, 64>& ExtRegs();
    const std::array<std::uint32_t, 64>& ExtRegs() const;

    std::uint32_t Cpsr() const;
    void SetCpsr(std::uint32_t value);

    std::uint32_t Fpscr() const;
    void SetFpscr(std::uint32_t value);

    void ClearExclusiveState();

    bool IsExecuting() const {
        return is_executing;
    }

    std::string Disassemble() const;

private:
    bool is_executing = false;

    struct Impl;
    std::unique_ptr<Impl> impl;
};

}
}
