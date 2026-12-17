// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <array>
#include <span>

#include "shader_recompiler/frontend/ampere/lower_to_maxwell.h"

namespace VideoCommon {

inline bool ApplyMkwZeroDepthFallback(std::span<const Shader::Ampere::Instruction> source,
                                      Shader::Ampere::LoweredProgram& program) {
    if (!program || source.size_bytes() != 0x3b0 ||
        Shader::Ampere::NativeProgramKey(source) != 0x5a4f3726590efb17ULL ||
        program.source_instruction_offsets.size() != source.size()) {
        return false;
    }
    constexpr size_t next_source = 0x2d0 / sizeof(Shader::Ampere::Instruction);
    const size_t insert = program.source_instruction_offsets[next_source];
    if (insert > program.instructions.size() ||
        (next_source != 0 && program.source_instruction_offsets[next_source - 1] > insert)) {
        return false;
    }
    constexpr u64 always = u64{7} << 16;
    constexpr std::array<u64, 3> fallback{
        0x5c40000000000000ULL | always | 250 | (u64{8} << 8) | (u64{9} << 20) |
            (u64{1} << 41) | (u64{7} << 48),
        0x5b50000000000000ULL | always | 250 | (u64{250} << 8) | (u64{255} << 20) |
            (u64{7} << 39) | (u64{1} << 44) | (u64{2} << 49),
        0x5c40000000000000ULL | always | 4 | (u64{4} << 8) | (u64{250} << 20) |
            (u64{1} << 41) | (u64{7} << 48),
    };
    program.instructions.insert(program.instructions.begin() + insert, fallback.begin(),
                                fallback.end());
    for (size_t index = next_source; index < program.source_instruction_offsets.size(); ++index) {
        program.source_instruction_offsets[index] += static_cast<u32>(fallback.size());
    }
    return true;
}

}
