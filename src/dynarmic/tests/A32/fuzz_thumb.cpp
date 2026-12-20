// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#include <algorithm>
#include <array>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string_view>
#include <tuple>

#include <catch2/catch_test_macros.hpp>
#include "dynarmic/mcl/bit.hpp"
#include "common/common_types.h"

#include "dynarmic/tests/rand_int.h"
#include "dynarmic/tests/unicorn_emu/a32_unicorn.h"
#include "dynarmic/tests/A32/testenv.h"
#include "dynarmic/tests/native/testenv.h"
#include "dynarmic/frontend/A32/FPSCR.h"
#include "dynarmic/frontend/A32/PSR.h"
#include "dynarmic/frontend/A32/a32_location_descriptor.h"
#include "dynarmic/frontend/A32/translate/a32_translate.h"
#include "dynarmic/interface/A32/a32.h"
#include "dynarmic/ir/basic_block.h"
#include "dynarmic/ir/opt_passes.h"

using namespace Dynarmic;

static A32::UserConfig GetUserConfig(ThumbTestEnv* testenv) {
    A32::UserConfig user_config;
    user_config.optimizations &= ~OptimizationFlag::FastDispatch;
    user_config.callbacks = testenv;
    return user_config;
}

using WriteRecords = std::map<u32, u8>;

struct ThumbInstGen final {
public:
    ThumbInstGen(
        std::string_view format, std::function<bool(u32)> is_valid = [](u32) { return true; })
            : is_valid(is_valid) {
        REQUIRE((format.size() == 16 || format.size() == 32));

        const auto bit_size = format.size();

        for (size_t i = 0; i < bit_size; i++) {
            const u32 bit = 1U << (bit_size - 1 - i);
            switch (format[i]) {
            case '0':
                mask |= bit;
                break;
            case '1':
                bits |= bit;
                mask |= bit;
                break;
            default:
                break;
            }
        }
    }

    u16 Generate16() const {
        u32 inst;

        do {
            const auto random = RandInt<u16>(0, 0xFFFF);
            inst = bits | (random & ~mask);
        } while (!is_valid(inst));

        ASSERT((inst & mask) == bits);

        return static_cast<u16>(inst);
    }

    u32 Generate32() const {
        u32 inst;

        do {
            const auto random = RandInt<u32>(0, 0xFFFFFFFF);
            inst = bits | (random & ~mask);
        } while (!is_valid(inst));

        ASSERT((inst & mask) == bits);

        return inst;
    }

private:
    u32 bits = 0;
    u32 mask = 0;
    std::function<bool(u32)> is_valid;
};

static bool DoesBehaviorMatch(const A32Unicorn<ThumbTestEnv>& uni, const A32::Jit& jit, const WriteRecords& interp_write_records, const WriteRecords& jit_write_records) {
    const auto interp_regs = uni.GetRegisters();
    const auto jit_regs = jit.Regs();

    return std::equal(interp_regs.begin(), interp_regs.end(), jit_regs.begin(), jit_regs.end()) && uni.GetCpsr() == jit.Cpsr() && interp_write_records == jit_write_records;
}

static void RunInstance(size_t run_number, ThumbTestEnv& test_env, A32::UserConfig const& config, A32Unicorn<ThumbTestEnv>& uni, A32::Jit& jit, const ThumbTestEnv::RegisterArray& initial_regs, size_t instruction_count, size_t instructions_to_execute_count) {
    uni.ClearPageCache();
    jit.ClearCache();


    uni.SetCpsr(0x000001F0);
    uni.SetRegisters(initial_regs);
    jit.SetCpsr(0x000001F0);
    jit.Regs() = initial_regs;

    test_env.modified_memory.clear();
    test_env.ticks_left = instructions_to_execute_count;
    uni.SetPC(uni.GetPC() | 1);
    uni.Run();
    const bool uni_code_memory_modified = test_env.code_mem_modified_by_guest;
    const auto interp_write_records = test_env.modified_memory;

    test_env.code_mem_modified_by_guest = false;
    test_env.modified_memory.clear();
    test_env.ticks_left = instructions_to_execute_count;
    CheckedRun([&]() { jit.Run(); });
    const bool jit_code_memory_modified = test_env.code_mem_modified_by_guest;
    const auto jit_write_records = test_env.modified_memory;
    test_env.code_mem_modified_by_guest = false;

    REQUIRE(uni_code_memory_modified == jit_code_memory_modified);
    if (uni_code_memory_modified) {
        return;
    }

    if (!DoesBehaviorMatch(uni, jit, interp_write_records, jit_write_records)) {
        printf("Failed at execution number %zu\n", run_number);

        printf("\nInstruction Listing: \n");
        for (size_t i = 0; i < instruction_count; i++)
            printf("%04x\n", test_env.code_mem[i]);

        printf("\nInitial Register Listing: \n");
        for (size_t i = 0; i < initial_regs.size(); i++) {
            printf("%4zu: %08x\n", i, initial_regs[i]);
        }

        printf("\nFinal Register Listing: \n");
        printf("      unicorn   jit\n");
        const auto uni_registers = uni.GetRegisters();
        for (size_t i = 0; i < uni_registers.size(); i++) {
            printf("%4zu: %08x %08x %s\n", i, uni_registers[i], jit.Regs()[i], uni_registers[i] != jit.Regs()[i] ? "*" : "");
        }
        printf("CPSR: %08x %08x %s\n", uni.GetCpsr(), jit.Cpsr(), uni.GetCpsr() != jit.Cpsr() ? "*" : "");

        printf("\nUnicorn Write Records:\n");
        for (const auto& record : interp_write_records) {
            printf("[%08x] = %02x\n", record.first, record.second);
        }

        printf("\nJIT Write Records:\n");
        for (const auto& record : jit_write_records) {
            printf("[%08x] = %02x\n", record.first, record.second);
        }

        A32::PSR cpsr;
        cpsr.T(true);

        IR::Block ir_block{A32::LocationDescriptor{0, {}, {}}};

        size_t num_insts = 0;
        while (num_insts < instructions_to_execute_count) {
            A32::LocationDescriptor descriptor = {u32(num_insts * 4), cpsr, A32::FPSCR{}};
            ir_block.Reset(descriptor);
            A32::Translate(ir_block, descriptor, &test_env, {});
            Optimization::Optimize(ir_block, config, {});
            printf("\n\nIR:\n%s", IR::DumpBlock(ir_block).c_str());
            printf("\n\nx86_64:\n");
            printf("%s", jit.Disassemble().c_str());
            num_insts += ir_block.CycleCount();
        }

#ifdef _MSC_VER
        __debugbreak();
#endif
        FAIL();
    }
}

void FuzzJitThumb16(const size_t instruction_count, const size_t instructions_to_execute_count, const size_t run_count, const std::function<u16()> instruction_generator) {
    ThumbTestEnv test_env;

    test_env.code_mem.resize(instruction_count + 1);
    test_env.code_mem.back() = 0xE7FE;

    A32::UserConfig config{GetUserConfig(&test_env)};
    A32Unicorn uni{test_env};
    A32::Jit jit{config};

    for (size_t run_number = 0; run_number < run_count; run_number++) {
        ThumbTestEnv::RegisterArray initial_regs;
        std::generate_n(initial_regs.begin(), initial_regs.size() - 1, [] { return RandInt<u32>(0, 0xFFFFFFFF); });
        initial_regs[15] = 0;

        std::generate_n(test_env.code_mem.begin(), instruction_count, instruction_generator);

        RunInstance(run_number, test_env, config, uni, jit, initial_regs, instruction_count, instructions_to_execute_count);
    }
}

void FuzzJitThumb32(const size_t instruction_count, const size_t instructions_to_execute_count, const size_t run_count, const std::function<u32()> instruction_generator) {
    ThumbTestEnv test_env;

    test_env.code_mem.resize(instruction_count * 2 + 1);
    test_env.code_mem.back() = 0xE7FE;

    A32Unicorn uni{test_env};
    A32::UserConfig config{GetUserConfig(&test_env)};
    A32::Jit jit{config};

    for (size_t run_number = 0; run_number < run_count; run_number++) {
        ThumbTestEnv::RegisterArray initial_regs;
        std::generate_n(initial_regs.begin(), initial_regs.size() - 1, [] { return RandInt<u32>(0, 0xFFFFFFFF); });
        initial_regs[15] = 0;

        for (size_t i = 0; i < instruction_count; i++) {
            const auto instruction = instruction_generator();
            const auto first_halfword = static_cast<u16>(mcl::bit::get_bits<0, 15>(instruction));
            const auto second_halfword = static_cast<u16>(mcl::bit::get_bits<16, 31>(instruction));

            test_env.code_mem[i * 2 + 0] = second_halfword;
            test_env.code_mem[i * 2 + 1] = first_halfword;
        }

        RunInstance(run_number, test_env, config, uni, jit, initial_regs, instruction_count, instructions_to_execute_count);
    }
}

TEST_CASE("Fuzz Thumb instructions set 1", "[JitX64][Thumb][Thumb16]") {
    const std::array instructions = {
        ThumbInstGen("00000xxxxxxxxxxx"),
        ThumbInstGen("00001xxxxxxxxxxx"),
        ThumbInstGen("00010xxxxxxxxxxx"),
        ThumbInstGen("000110oxxxxxxxxx"),
        ThumbInstGen("000111oxxxxxxxxx"),
        ThumbInstGen("001ooxxxxxxxxxxx"),
        ThumbInstGen("010000ooooxxxxxx"),
        ThumbInstGen("010001000hxxxxxx"),
        ThumbInstGen("0100010101xxxxxx",
                     [](u32 inst) { return mcl::bit::get_bits<3, 5>(inst) != 0b111; }),
        ThumbInstGen("0100010110xxxxxx",
                     [](u32 inst) { return mcl::bit::get_bits<0, 2>(inst) != 0b111; }),
        ThumbInstGen("010001100hxxxxxx"),
        ThumbInstGen("10110000oxxxxxxx"),
        ThumbInstGen("10110010ooxxxxxx"),
        ThumbInstGen("1011101000xxxxxx"),
        ThumbInstGen("1011101001xxxxxx"),
        ThumbInstGen("1011101011xxxxxx"),
        ThumbInstGen("01001xxxxxxxxxxx"),
        ThumbInstGen("0101oooxxxxxxxxx"),
        ThumbInstGen("011xxxxxxxxxxxxx"),
        ThumbInstGen("1000xxxxxxxxxxxx"),
        ThumbInstGen("1001xxxxxxxxxxxx"),
        ThumbInstGen("1011010xxxxxxxxx",
                     [](u32 inst) { return mcl::bit::get_bits<0, 7>(inst) != 0; }),
        ThumbInstGen("10111100xxxxxxxx",
                     [](u32 inst) { return mcl::bit::get_bits<0, 7>(inst) != 0; }),
        ThumbInstGen("1100xxxxxxxxxxxx",
                     [](u32 inst) {
                         const u32 rn = mcl::bit::get_bits<8, 10>(inst);
                         return (inst & (1U << rn)) == 0 && mcl::bit::get_bits<0, 7>(inst) != 0;
                     }),
#if 0
        ThumbInstGen("101101100101x000"),
#endif
    };

    const auto instruction_select = [&]() -> u16 {
        const auto inst_index = RandInt<size_t>(0, instructions.size() - 1);

        return instructions[inst_index].Generate16();
    };

    SECTION("single instructions") {
        FuzzJitThumb16(1, 2, 10000, instruction_select);
    }

    SECTION("short blocks") {
        FuzzJitThumb16(5, 6, 3000, instruction_select);
    }

#if 0
    SECTION("long blocks") {
        FuzzJitThumb16(1024, 1025, 1000, instruction_select);
    }
#endif
}

TEST_CASE("Fuzz Thumb instructions set 2 (affects PC)", "[JitX64][Thumb][Thumb16]") {
    const std::array instructions = {
#if 0
        ThumbInstGen("01000111xmmmm000",
                     [](u32 inst){
                         const u32 Rm = mcl::bit::get_bits<3, 6>(inst);
                         return Rm != 15;
                     }),
#endif
        ThumbInstGen("1010oxxxxxxxxxxx"),
        ThumbInstGen("11100xxxxxxxxxxx"),
        ThumbInstGen("01000100h0xxxxxx"),
        ThumbInstGen("01000110h0xxxxxx"),
        ThumbInstGen("1101ccccxxxxxxxx",
                     [](u32 inst) {
                         const u32 c = mcl::bit::get_bits<9, 12>(inst);
                         return c < 0b1110;
                     }),
        ThumbInstGen("1011o0i1iiiiinnn"),
        ThumbInstGen("10110110011x0xxx"),

#if 0
        ThumbInstGen("10111101xxxxxxxx"),
#endif
    };

    const auto instruction_select = [&]() -> u16 {
        const auto inst_index = RandInt<size_t>(0, instructions.size() - 1);

        return instructions[inst_index].Generate16();
    };

    FuzzJitThumb16(1, 1, 10000, instruction_select);
}

TEST_CASE("Fuzz Thumb32 instructions set", "[JitX64][Thumb][Thumb32]") {
    const auto three_reg_not_r15 = [](u32 inst) {
        const auto d = mcl::bit::get_bits<8, 11>(inst);
        const auto m = mcl::bit::get_bits<0, 3>(inst);
        const auto n = mcl::bit::get_bits<16, 19>(inst);
        return d != 15 && m != 15 && n != 15;
    };

    const std::array instructions = {
        ThumbInstGen("111110101011nnnn1111dddd1000mmmm",
                     [](u32 inst) {
                         const auto d = mcl::bit::get_bits<8, 11>(inst);
                         const auto m = mcl::bit::get_bits<0, 3>(inst);
                         const auto n = mcl::bit::get_bits<16, 19>(inst);
                         return m == n && d != 15 && m != 15;
                     }),
        ThumbInstGen("111110101000nnnn1111dddd1000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd1001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd1011mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd1010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0001mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd1010mmmm",
                     [](u32 inst) {
                         const auto d = mcl::bit::get_bits<8, 11>(inst);
                         const auto m = mcl::bit::get_bits<0, 3>(inst);
                         const auto n = mcl::bit::get_bits<16, 19>(inst);
                         return m == n && d != 15 && m != 15;
                     }),
        ThumbInstGen("111110101001nnnn1111dddd1000mmmm",
                     [](u32 inst) {
                         const auto d = mcl::bit::get_bits<8, 11>(inst);
                         const auto m = mcl::bit::get_bits<0, 3>(inst);
                         const auto n = mcl::bit::get_bits<16, 19>(inst);
                         return m == n && d != 15 && m != 15;
                     }),
        ThumbInstGen("111110101001nnnn1111dddd1001mmmm",
                     [](u32 inst) {
                         const auto d = mcl::bit::get_bits<8, 11>(inst);
                         const auto m = mcl::bit::get_bits<0, 3>(inst);
                         const auto n = mcl::bit::get_bits<16, 19>(inst);
                         return m == n && d != 15 && m != 15;
                     }),
        ThumbInstGen("111110101001nnnn1111dddd1011mmmm",
                     [](u32 inst) {
                         const auto d = mcl::bit::get_bits<8, 11>(inst);
                         const auto m = mcl::bit::get_bits<0, 3>(inst);
                         const auto n = mcl::bit::get_bits<16, 19>(inst);
                         return m == n && d != 15 && m != 15;
                     }),
        ThumbInstGen("111110101000nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd1000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0010mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0000mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0110mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101000nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101001nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101010nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0101mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101110nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101100nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
        ThumbInstGen("111110101101nnnn1111dddd0100mmmm",
                     three_reg_not_r15),
    };

    const auto instruction_select = [&]() -> u32 {
        const auto inst_index = RandInt<size_t>(0, instructions.size() - 1);

        return instructions[inst_index].Generate32();
    };

    SECTION("single instructions") {
        FuzzJitThumb32(1, 2, 10000, instruction_select);
    }

    SECTION("short blocks") {
        FuzzJitThumb32(5, 6, 3000, instruction_select);
    }
}

TEST_CASE("Verify fix for off by one error in MemoryRead<32> worked", "[Thumb][Thumb16]") {
    ThumbTestEnv test_env;

    A32Unicorn<ThumbTestEnv> uni{test_env};
    A32::UserConfig config{GetUserConfig(&test_env)};
    A32::Jit jit{config};

    constexpr ThumbTestEnv::RegisterArray initial_regs{
        0xe90ecd70,
        0x3e3b73c3,
        0x571616f9,
        0x0b1ef45a,
        0xb3a829f2,
        0x915a7a6a,
        0x579c38f4,
        0xd9ffe391,
        0x55b6682b,
        0x458d8f37,
        0x8f3eb3dc,
        0xe18c0e7d,
        0x6752657a,
        0x00001766,
        0xdbbf23e3,
        0x00000000,
    };

    test_env.code_mem = {
        0x40B8,
        0x01CA,
        0x83A1,
        0x708A,
        0xBCC4,
        0xE7FE,
    };

    RunInstance(1, test_env, config, uni, jit, initial_regs, 5, 5);
}
