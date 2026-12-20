// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <array>
#include <span>

#include "common/common_types.h"

namespace Core::NvnHle::Thunk {

inline constexpr u32 SlotCount = 2048;
inline constexpr u32 SlotBytes = 16;
inline constexpr u32 CodeBytes = SlotCount * SlotBytes;
inline constexpr u32 TableOffset = CodeBytes;
inline constexpr u32 TableBytes = SlotCount * 8;
inline constexpr u32 BindingOffset = TableOffset + TableBytes;
inline constexpr u32 BindingBytes = 256 * 512;
inline constexpr u32 RegionBytes = BindingOffset + BindingBytes;
inline constexpr u32 ReturnSlot = SlotCount - 1;
inline constexpr u32 SvcBase = 0x8000;

inline constexpr u32 BrX16 = 0xD61F0200;
inline constexpr u32 Brk0 = 0xD4200000;

[[nodiscard]] constexpr u32 EncodeSvc(u32 imm16) {
    return 0xD4000001u | ((imm16 & 0xFFFFu) << 5);
}

[[nodiscard]] constexpr u32 EncodeLdrX16Literal(s32 byte_offset) {
    return 0x58000000u | ((static_cast<u32>(byte_offset >> 2) & 0x7FFFFu) << 5) | 16u;
}

[[nodiscard]] constexpr u32 SlotOffset(u32 slot) {
    return slot * SlotBytes;
}

[[nodiscard]] constexpr u32 TableEntryOffset(u32 slot) {
    return TableOffset + slot * 8;
}

[[nodiscard]] constexpr std::array<u32, 4> SlotWords(u32 slot) {
    const s32 ldr_pc = static_cast<s32>(SlotOffset(slot) + 4);
    const s32 distance = static_cast<s32>(TableEntryOffset(slot)) - ldr_pc;
    return {EncodeSvc(SvcBase + slot), EncodeLdrX16Literal(distance), BrX16, Brk0};
}

[[nodiscard]] constexpr std::array<u32, 4> DirectSlotWords(u32 slot) {
    constexpr u32 ret = 0xD65F03C0;
    return {EncodeSvc(SvcBase + slot), ret, Brk0, Brk0};
}

inline constexpr std::array<u32, 4> TextureHandleWords{
    0x93407C20,
    0x93407C51,
    0xAA115000,
    0xD65F03C0,
};

[[nodiscard]] bool DecodeLdrX16Literal(u32 word, u64 pc, u64& literal_address);

void WriteSlotCode(std::span<u8> region);

}
