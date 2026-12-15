// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "common/common_types.h"

namespace Shader::Ampere {

struct Instruction {
    // Trivial so UnpackNativeAmpereCode can memcpy packed words into it.
    std::array<u32, 4> words;

    [[nodiscard]] constexpr u32 Bits(u32 offset, u32 count) const noexcept {
        u64 bits = words[offset / 32];
        if (offset / 32 + 1 < words.size()) {
            bits |= u64{words[offset / 32 + 1]} << 32;
        }
        return static_cast<u32>((bits >> (offset % 32)) & ((u64{1} << count) - 1));
    }
};
static_assert(sizeof(Instruction) == 16);

constexpr u32 FirstRootTableBank = 24;
constexpr u32 RootTableCount = 8;
constexpr u32 RootTableBytes = 0x100;
constexpr u32 PackedRootTableBank = 17;

[[nodiscard]] constexpr u32 ConstantBank(const Instruction& insn) noexcept {
    const u32 bank = insn.Bits(54, 5);
    return bank >= FirstRootTableBank ? PackedRootTableBank : bank;
}

[[nodiscard]] constexpr u32 ConstantOffset(const Instruction& insn) noexcept {
    const u32 bank = insn.Bits(54, 5);
    const u32 table_offset =
        bank >= FirstRootTableBank ? (bank - FirstRootTableBank) * RootTableBytes : 0;
    return insn.Bits(38, 16) + table_offset;
}

/// The offset of an indexed constant load (LDC c[b][Ra + imm], ULDC c[b][URa + imm]): the
/// immediate is signed, as Maxwell's LDC offset (Ocarina of Time's foliage culling reads
/// c[0x4][R15 - 0x1e]).
[[nodiscard]] constexpr u32 IndexedConstantOffset(const Instruction& insn) noexcept {
    const u32 bank = insn.Bits(54, 5);
    const u32 table_offset =
        bank >= FirstRootTableBank ? (bank - FirstRootTableBank) * RootTableBytes : 0;
    return static_cast<u32>(static_cast<s32>(static_cast<s16>(insn.Bits(38, 16)))) + table_offset;
}

enum class TessellationStage : u8 { None, Control, Evaluation };

struct LoweringOptions {
    bool geometry{};
    bool tensor{};
    bool compact_tensor{};
    u64 native_code_address{};
    // Validation only. Translation gets the stage from the live or cached environment.
    TessellationStage tessellation_stage{};
    bool register_copies{};
};

/// Non-owning view of a native Ampere program ready for direct translation.
struct NativeAmpereView {
    std::span<const Instruction> code;
    LoweringOptions options{};
    bool uses_async_copy{};
    const std::vector<u8>* branch_targets{};
};

// Byte uniform loads, ULEA carries to UP3, two-source F2IP and I2F.U8 of a UR byte. Without them
// five of Ocarina of Time's compute programs are rejected on every dispatch (LOD vegetation).
inline bool LowerExtended() {
    const char* value = std::getenv("EDEN_NX2_LOWER_EXTENDED");
    return value == nullptr || value[0] != '0';
}

[[nodiscard]] inline std::optional<std::string_view> ResolveTensorMode(
    const LoweringOptions& options) {
    static const std::optional<std::string> forced_mode = []() -> std::optional<std::string> {
        const char* value = std::getenv("EDEN_NX2_TENSOR");
        return value ? std::optional<std::string>{value} : std::nullopt;
    }();
    if (forced_mode) {
        return std::string_view{*forced_mode};
    }
    if (!options.tensor) {
        return std::nullopt;
    }
    return options.compact_tensor ? std::string_view{"compact"} : std::string_view{"1"};
}

// EDEN_NX2_STRONG_GLOBAL_FENCE=1: LDG/STG .STRONG.GPU fenced with MEMBAR.GL on both sides
// (Hookshot 2bbe7e183d). Off by default; part of the NVN translation key (TranslationSwitches).
inline bool StrongGlobalFence() {
    static const bool enabled = [] {
        const char* value = std::getenv("EDEN_NX2_STRONG_GLOBAL_FENCE");
        return value != nullptr && value[0] == '1';
    }();
    return enabled;
}

inline u64 NativeProgramKey(std::span<const Instruction> source) {
    u64 hash = 14695981039346656037ULL;
    for (const auto& instruction : source) {
        for (const u32 word : instruction.words) {
            for (u32 byte = 0; byte < 4; ++byte) {
                hash = (hash ^ ((word >> (byte * 8)) & 255)) * 1099511628211ULL;
            }
        }
    }
    return hash;
}

constexpr u64 NativeAmpereCodeMagic = 0x455245504d41584eULL; // "NXAMPERE"

[[nodiscard]] inline bool UsesNativeCodeAddress(std::span<const Instruction> code) {
    return std::ranges::any_of(code, [](const Instruction& insn) {
        // LEPC writing to a register, excluding instructions guarded by @!PT.
        return insn.Bits(0, 12) == 0x34e && insn.Bits(16, 8) != 255 && insn.Bits(12, 4) != 15;
    });
}

[[nodiscard]] inline bool UsesTensorMode(std::span<const Instruction> code) {
    return std::ranges::any_of(code, [](const Instruction& insn) {
        return insn.Bits(0, 12) == 0x23c && insn.Bits(12, 4) != 15; // HMMA, excluding @!PT
    });
}

[[nodiscard]] inline bool HasNativeAmpereCode(std::span<const u64> code) noexcept {
    return code.size() >= 14 && code.back() == NativeAmpereCodeMagic;
}

[[nodiscard]] inline std::vector<u64> PackNativeAmpereCode(std::span<const u64> header,
                                                           std::span<const Instruction> native,
                                                           const LoweringOptions& options,
                                                           bool uses_async_copy) {
    std::vector<u64> packed;
    packed.reserve(header.size() + native.size() * 2 + 4);
    packed.insert(packed.end(), header.begin(), header.end());
    if (!native.empty()) {
        const size_t base = packed.size();
        packed.resize(base + native.size() * 2);
        std::memcpy(packed.data() + base, native.data(), native.size_bytes());
    }
    // The live title can enable tensor mode for every shader. Match the offline key when
    // the program never uses that mode.
    const bool uses_tensor = (options.tensor || options.compact_tensor) && UsesTensorMode(native);
    const u64 flags = (u64{options.geometry} << 0) | (u64{uses_tensor && options.tensor} << 1) |
                      (u64{uses_tensor && options.compact_tensor} << 2) |
                      (u64{uses_async_copy} << 3);
    packed.push_back(flags);
    packed.push_back(options.native_code_address && UsesNativeCodeAddress(native)
                         ? options.native_code_address
                         : 0);
    packed.push_back(static_cast<u64>(native.size()));
    packed.push_back(NativeAmpereCodeMagic);
    return packed;
}

struct UnpackedNativeAmpere {
    std::vector<Instruction> instructions;
    LoweringOptions options{};
    bool uses_async_copy{};
};

[[nodiscard]] inline std::optional<UnpackedNativeAmpere> UnpackNativeAmpereCode(
    std::span<const u64> code, size_t header_words = 10) {
    if (!HasNativeAmpereCode(code)) {
        return std::nullopt;
    }
    const u64 count = code[code.size() - 2];
    if (count == 0 || count > 65536 || header_words + count * 2 + 4 != code.size()) {
        return std::nullopt;
    }
    const u64 flags = code[code.size() - 4];
    UnpackedNativeAmpere out;
    out.options.geometry = (flags & (u64{1} << 0)) != 0;
    out.options.tensor = (flags & (u64{1} << 1)) != 0;
    out.options.compact_tensor = (flags & (u64{1} << 2)) != 0;
    out.options.native_code_address = code[code.size() - 3];
    out.uses_async_copy = (flags & (u64{1} << 3)) != 0;
    out.instructions.resize(static_cast<size_t>(count));
    std::memcpy(out.instructions.data(), code.data() + header_words,
                out.instructions.size() * sizeof(Instruction));
    return out;
}

} // namespace Shader::Ampere
