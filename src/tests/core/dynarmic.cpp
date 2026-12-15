// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "dynarmic/tests/A64/testenv.h"

TEST_CASE("Dynarmic preserves live scalar and vector values across spills", "[dynarmic]") {
    A64TestEnv env;
    Dynarmic::A64::UserConfig config{};
    config.callbacks = &env;
    config.code_cache_size = 8 * 1024 * 1024;
    Dynarmic::A64::Jit jit{config};
    auto regs = jit.GetRegisters();
    auto vectors = jit.GetVectors();
    for (u32 i = 0; i < regs.size(); ++i) {
        regs[i] = (u64{i} + 1) * 0x9e3779b97f4a7c15ULL;
        vectors[i] = {regs[i], ~regs[i]};
    }
    jit.SetRegisters(regs);
    jit.SetVectors(vectors);

    // Keep more values live than fit in the host registers. A single long block
    // also exercises collisions in the IR name hints and repeated input operands.
    for (u32 round = 0; round < 4; ++round) {
        for (u32 i = 0; i < regs.size(); ++i) {
            const u32 n = (i + 7) % 31;
            const u32 m = round == 2 ? n : (i + 17) % 31;
            const u32 operands = (m << 16) | (n << 5) | i;
            env.code_mem.push_back(0x8b000000 | operands); // ADD Xd, Xn, Xm
            regs[i] = regs[n] + regs[m];
            env.code_mem.push_back(0x4ee08400 | operands); // ADD Vd.2D, Vn.2D, Vm.2D
            for (size_t lane = 0; lane < 2; ++lane) {
                vectors[i][lane] = vectors[n][lane] + vectors[m][lane];
            }
        }
    }
    env.code_mem.push_back(0x14000000); // B .
    env.ticks_left = env.code_mem.size();
    jit.Run();
    CHECK(jit.GetRegisters() == regs);
    CHECK(jit.GetVectors() == vectors);
    CHECK(jit.GetPC() == (env.code_mem.size() - 1) * sizeof(u32));
}
