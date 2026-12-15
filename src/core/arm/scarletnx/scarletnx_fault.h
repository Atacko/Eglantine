// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstring>
#include <span>

#include "common/common_types.h"

namespace Core {

enum class ScarletNxAccess { Unknown, Read, Write, Execute };

constexpr ScarletNxAccess X86PageAccess(u64 error) {
    if (error & (1U << 4)) {
        return ScarletNxAccess::Execute;
    }
    return (error & (1U << 1)) ? ScarletNxAccess::Write : ScarletNxAccess::Read;
}

constexpr ScarletNxAccess Arm64PageAccess(u64 syndrome) {
    // ESR exception class for an instruction or data abort from user mode.
    switch ((syndrome >> 26) & 0x3f) {
    case 0x20:
        return ScarletNxAccess::Execute;
    case 0x24:
        return (syndrome & (1U << 6)) ? ScarletNxAccess::Write : ScarletNxAccess::Read;
    default:
        return ScarletNxAccess::Unknown;
    }
}

// Linux AArch64 stores ESR in a variable-length, 16-byte-aligned signal record.
// A missing or malformed record must never be guessed to be a read.
inline ScarletNxAccess LinuxArm64PageAccess(std::span<const u8> records) {
    constexpr u32 EsrMagic = 0x45535201;
    while (records.size() >= 16) {
        u32 magic, size;
        std::memcpy(&magic, records.data(), sizeof(magic));
        std::memcpy(&size, records.data() + 4, sizeof(size));
        if (!magic || size < 16 || size % 16 != 0 || size > records.size()) {
            break;
        }
        if (magic == EsrMagic) {
            u64 esr;
            std::memcpy(&esr, records.data() + 8, sizeof(esr));
            return Arm64PageAccess(esr);
        }
        records = records.subspan(size);
    }
    return ScarletNxAccess::Unknown;
}

} // namespace Core
