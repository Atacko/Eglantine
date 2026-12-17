// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <numeric>

#include <catch2/catch_test_macros.hpp>

#include "dynarmic/interface/jit_creation.h"
#include "dynarmic/tests/A32/testenv.h"
#include "dynarmic/tests/A64/testenv.h"

namespace {

template <typename Config, typename Jit>
auto MinimumCacheSize(Config config, std::optional<Jit>& jit) {
    auto largest_failure = decltype(config.code_cache_size){0};
    auto smallest_success = config.code_cache_size;
    while (smallest_success - largest_failure > 1) {
        config.code_cache_size = std::midpoint(largest_failure, smallest_success);
        if (Dynarmic::TryCreateJit(config, jit)) {
            smallest_success = config.code_cache_size;
            jit.reset();
        } else {
            largest_failure = config.code_cache_size;
        }
    }
    return smallest_success;
}

}

TEST_CASE("A32 JIT initialization reports code cache exhaustion", "[jit_creation]") {
    ArmTestEnv env;
    Dynarmic::A32::UserConfig config{.callbacks = &env};
    std::optional<Dynarmic::A32::Jit> jit;
    const auto default_cache_size = config.code_cache_size;

    config.code_cache_size = 1024 * 1024;
    CHECK_FALSE(Dynarmic::TryCreateJit(config, jit));
    CHECK_FALSE(jit.has_value());

    config.code_cache_size = default_cache_size;
    REQUIRE(Dynarmic::TryCreateJit(config, jit));
    CHECK(jit.has_value());
}

TEST_CASE("A64 JIT initialization reports code cache exhaustion", "[jit_creation]") {
    A64TestEnv env;
    Dynarmic::A64::UserConfig config{.callbacks = &env};
    std::optional<Dynarmic::A64::Jit> jit;
    const auto default_cache_size = config.code_cache_size;

    config.code_cache_size = 1024 * 1024;
    CHECK_FALSE(Dynarmic::TryCreateJit(config, jit));
    CHECK_FALSE(jit.has_value());

    config.code_cache_size = default_cache_size;
    REQUIRE(Dynarmic::TryCreateJit(config, jit));
    CHECK(jit.has_value());
}

TEST_CASE("A64 JIT halts when the code cache cannot fit a guest instruction", "[jit_creation]") {
    A64TestEnv env;
    env.code_mem = {0x8b020020};
    env.ticks_left = 1;
    Dynarmic::A64::UserConfig config{.callbacks = &env};
    std::optional<Dynarmic::A64::Jit> jit;

    const auto smallest_success = MinimumCacheSize(config, jit);

    SECTION("single step") {
        config.code_cache_size = smallest_success;
        REQUIRE(Dynarmic::TryCreateJit(config, jit));
        CHECK(Dynarmic::Has(jit->Step(), Dynarmic::HaltReason::CodeGenerationFailure));
        CHECK(Dynarmic::Has(jit->Run(), Dynarmic::HaltReason::CodeGenerationFailure));
    }

    SECTION("lookup from generated code") {
        env.code_mem.resize(128, 0xf9000020);
        env.code_mem[0] = 0x14000002;
        env.code_mem.push_back(0x14000000);
        env.ticks_left = 256;
        config.code_cache_size = smallest_success + 512;
        REQUIRE(Dynarmic::TryCreateJit(config, jit));
        CHECK(Dynarmic::Has(jit->Run(), Dynarmic::HaltReason::CodeGenerationFailure));
        CHECK(jit->GetPC() == 8);
    }
}

TEST_CASE("A32 JIT halts when the code cache cannot fit a guest instruction", "[jit_creation]") {
    ArmTestEnv env;
    env.code_mem = {0xe0810002};
    env.ticks_left = 1;
    Dynarmic::A32::UserConfig config{.callbacks = &env};
    std::optional<Dynarmic::A32::Jit> jit;

    const auto smallest_success = MinimumCacheSize(config, jit);

    SECTION("single step") {
        config.code_cache_size = smallest_success;
        REQUIRE(Dynarmic::TryCreateJit(config, jit));
        CHECK(Dynarmic::Has(jit->Step(), Dynarmic::HaltReason::CodeGenerationFailure));
        CHECK(Dynarmic::Has(jit->Run(), Dynarmic::HaltReason::CodeGenerationFailure));
    }

    SECTION("lookup from generated code") {
        env.code_mem.resize(128, 0xe5810000);
        env.code_mem[0] = 0xea000000;
        env.code_mem.push_back(0xeafffffe);
        env.ticks_left = 256;
        config.code_cache_size = smallest_success + 512;
        REQUIRE(Dynarmic::TryCreateJit(config, jit));
        CHECK(Dynarmic::Has(jit->Run(), Dynarmic::HaltReason::CodeGenerationFailure));
        CHECK(jit->Regs()[15] == 8);
    }
}
