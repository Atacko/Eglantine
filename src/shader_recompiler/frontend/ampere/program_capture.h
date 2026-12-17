// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "shader_recompiler/frontend/ampere/instruction.h"

namespace Shader::Ampere {
class ProgramCaptureState {
public:
    enum class Result { Continue, Complete, InvalidTarget };
    static constexpr u32 MaximumInstructions = 65536;

    Result Observe(const Instruction& instruction, u32 index) {
        const u32 opcode = instruction.Bits(0, 12);
        const u32 pred = instruction.Bits(12, 4);
        if (pred == 15) {
            return Result::Continue;
        }
        if (opcode == 0x944 || opcode == 0x947 || opcode == 0x945) {
            const u32 low = instruction.words[1] & (opcode == 0x947 ? ~3U : ~0U);
            const u64 raw = low | (u64{instruction.words[2] & 0x3ffff} << 32);
            const s64 relative = opcode == 0x945 ? static_cast<s32>(instruction.words[1])
                                                : static_cast<s64>(raw << 14) >> 14;
            const s64 target = s64{index} * 16 + 16 + relative;
            if (target < 0 || target % 16 || target >= MaximumInstructions * 16)
                return Result::InvalidTarget;
            if (opcode == 0x944) {
                last_call_target = (std::max)(last_call_target, static_cast<u32>(target / 16));
            } else {
                last_forward_target =
                    (std::max)(last_forward_target, static_cast<u32>(target / 16));
            }
            if (opcode == 0x947 && computed_branch && pred == 7 &&
                instruction.Bits(87, 4) == 7 && instruction.Bits(32, 2) != 2 &&
                index >= last_forward_target && index >= last_call_target &&
                target == s64{index} * 16)
                return Result::Complete;
            if (opcode == 0x947 && instruction.Bits(12, 4) == 7 && instruction.Bits(87, 4) == 7 &&
                instruction.Bits(32, 2) != 2 && target == s64{index} * 16 &&
                index >= last_forward_target &&
                index >= last_call_target && fallback_end == 0)
                fallback_end = index + 1;
        }
        if (opcode == 0x949 || opcode == 0x958) computed_branch = true;
        if (computed_branch) return Result::Continue;
        if (opcode == 0x94d && pred == 7 && instruction.Bits(87, 4) == 7 &&
            instruction.Bits(84, 2) == 0 && index >= last_forward_target) {
            if (index >= last_call_target) return Result::Complete;
            main_exited = true;
        }
        if (opcode == 0x950 && pred == 7 && main_exited &&
            index >= last_call_target && index >= last_forward_target)
            return Result::Complete;
        return Result::Continue;
    }

    u32 FallbackEnd() const {
        return fallback_end;
    }

private:
    u32 fallback_end{};
    u32 last_call_target{};
    u32 last_forward_target{};
    bool main_exited{};
    bool computed_branch{};
};
}
