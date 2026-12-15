// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <cstring>
#include <windows.h>

#include "common/common_types.h"

namespace Core::ScarletNxWin64 {

// Only the indexed register stores emitted by the pinned Sail backend are supported.
// The address reported by Windows must match exactly. Atomic operations, stores spanning
// pages and unknown encodings must never be approximated by a plain memory copy.
template <size_t PageSize, typename Write>
bool TryStore(CONTEXT& context, uintptr_t arena, u64 fault_address, Write write) {
    const auto* code = reinterpret_cast<const u8*>(context.Rip);
    size_t pos = 0;
    const bool has_prefix = code[pos] == 0x66 || code[pos] == 0xf2 || code[pos] == 0xf3;
    const u8 prefix = has_prefix ? code[pos++] : 0;
    const u8 rex = (code[pos] & 0xf0) == 0x40 ? code[pos++] : 0;
    const u8 op = code[pos++];
    const bool vector = op == 0x0f;
    size_t size{};
    if (vector) {
        const u8 second = code[pos++];
        if (second == 0x7f && (prefix == 0xf3 || prefix == 0x66)) {
            size = 16;
        } else if (second == 0x11) {
            size = prefix == 0xf3 ? 4 : prefix == 0xf2 ? 8 : 16;
        } else if (second == 0x7e && prefix == 0x66) {
            size = (rex & 8) ? 8 : 4; // MOVQ / MOVD from XMM
        } else if (second == 0xd6 && prefix == 0x66) {
            size = 8;
        } else {
            return false;
        }
    } else if ((op == 0x88 || op == 0x89) && (prefix == 0 || prefix == 0x66)) {
        size = op == 0x88 ? 1 : (rex & 8) ? 8 : prefix == 0x66 ? 2 : 4;
    } else {
        return false;
    }

    const u8 modrm = code[pos++];
    const u8 mod = modrm >> 6;
    const unsigned reg = ((modrm >> 3) & 7) | ((rex & 4) << 1);
    if (mod == 3 || (modrm & 7) != 4 || (size == 1 && !rex && reg >= 4)) {
        return false;
    }
    const u8 sib = code[pos++];
    const unsigned base = (sib & 7) | ((rex & 1) << 3);
    const unsigned index = ((sib >> 3) & 7) | ((rex & 2) << 2);
    if ((sib >> 6) != 0 || (mod == 0 && (base & 7) == 5) || index == 4) {
        return false;
    }
    const std::array<u64, 16> regs{context.Rax, context.Rcx, context.Rdx, context.Rbx,
                                   context.Rsp, context.Rbp, context.Rsi, context.Rdi,
                                   context.R8, context.R9, context.R10, context.R11,
                                   context.R12, context.R13, context.R14, context.R15};
    s32 displacement{};
    if (mod == 1) {
        displacement = static_cast<s8>(code[pos++]);
    } else if (mod == 2) {
        std::memcpy(&displacement, code + pos, sizeof(displacement));
        pos += sizeof(displacement);
    }
    const u64 address = regs[base] + regs[index] + displacement - arena;
    if (address != fault_address || size > PageSize - (address % PageSize)) {
        return false;
    }
    const void* data = vector ? static_cast<const void*>(&context.FltSave.XmmRegisters[reg])
                              : static_cast<const void*>(&regs[reg]);
    if (!write(address, data, size)) {
        return false;
    }
    context.Rip += pos;
    return true;
}

} // namespace Core::ScarletNxWin64
