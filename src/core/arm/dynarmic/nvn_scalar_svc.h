// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>

#include "common/common_types.h"
#include "core/hle/nvn/thunk_encoding.h"
#include "dynarmic/interface/A64/a64.h"

namespace Core {

// Dynarmic has already flushed the AArch64 registers and set PC past the SVC. The generated
// CheckHalt still runs after the callback, including when the callback supplies a new PC.
template <typename ReadCode, typename Dispatch>
bool TryNvnScalarSvc(Dynarmic::A64::Jit& jit, u32 svc, ReadCode&& read_code, Dispatch&& dispatch) {
    const u64 pc = jit.GetPC();
    const u64 lr = jit.GetRegister(30);
    if ((lr & 3) != 0 || (lr >> 48) != 0 || pc < sizeof(u32) ||
        svc < NvnHle::Thunk::SvcBase || svc >= NvnHle::Thunk::SvcBase + NvnHle::Thunk::SlotCount) {
        return false;
    }
    std::array<u32, 4> words{};
    if (!read_code(pc - sizeof(u32), words) ||
        (words != NvnHle::Thunk::DirectSlotWords(svc - NvnHle::Thunk::SvcBase) &&
         words != NvnHle::Thunk::SlotWords(svc - NvnHle::Thunk::SvcBase))) {
        return false;
    }
    std::array<u64, 4> values{};
    for (size_t i = 0; i < values.size(); ++i) {
        values[i] = jit.GetRegister(i + 1);
    }
    u64 x0 = jit.GetRegister(0);
    if (!dispatch(pc, x0, values)) {
        return false;
    }
    jit.SetRegister(0, x0);
    jit.SetPC(lr);
    return true;
}

} // namespace Core
