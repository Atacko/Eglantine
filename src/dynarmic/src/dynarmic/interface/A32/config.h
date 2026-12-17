// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2016 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "dynarmic/frontend/A32/translate/translate_callbacks.h"
#include "dynarmic/interface/A32/arch_version.h"
#include "dynarmic/interface/optimization_flags.h"

namespace Dynarmic {
class ExclusiveMonitor;
}

namespace Dynarmic {
namespace A32 {

using VAddr = std::uint32_t;

class Coprocessor;

enum class Exception {
    UndefinedInstruction,
    UnpredictableInstruction,
    DecodeError,
    SendEvent,
    SendEventLocal,
    WaitForInterrupt,
    WaitForEvent,
    Yield,
    Breakpoint,
    PreloadData,
    PreloadDataWithIntentToWrite,
    PreloadInstruction,
    NoExecuteFault,
};

struct UserCallbacks : public TranslateCallbacks {
    virtual ~UserCallbacks() = default;

    std::optional<std::uint32_t> MemoryReadCode(VAddr vaddr) override {
        return std::uint32_t(MemoryRead(vaddr, sizeof(std::uint32_t)));
    }

    bool PreCodeReadHook(bool , VAddr , A32::IREmitter& ) override { return true; }

    void PreCodeTranslationHook(bool , VAddr , A32::IREmitter& ) override {}

    virtual std::uint64_t MemoryRead(VAddr vaddr, std::size_t size) = 0;

    virtual void MemoryWrite(VAddr vaddr, std::uint64_t value, std::size_t size) = 0;

    virtual bool MemoryWriteExclusive8(VAddr , std::uint8_t , std::uint8_t ) { return false; }
    virtual bool MemoryWriteExclusive16(VAddr , std::uint16_t , std::uint16_t ) { return false; }
    virtual bool MemoryWriteExclusive32(VAddr , std::uint32_t , std::uint32_t ) { return false; }
    virtual bool MemoryWriteExclusive64(VAddr , std::uint64_t , std::uint64_t ) { return false; }

    virtual bool IsReadOnlyMemory(VAddr ) { return false; }

    virtual void CallSVC(std::uint32_t swi) = 0;

    virtual void ExceptionRaised(VAddr pc, Exception exception) = 0;

    virtual void InstructionSynchronizationBarrierRaised() {}

    virtual void AddTicks(std::uint64_t ticks) = 0;
    virtual std::uint64_t GetTicksRemaining() = 0;
    std::uint64_t GetTicksForCode(bool , VAddr , std::uint32_t ) override { return 1; }
};

struct UserConfig {
    bool HasOptimization(OptimizationFlag f) const {
        if (!unsafe_optimizations) {
            f &= all_safe_optimizations;
        }
        return (f & optimizations) != no_optimizations;
    }

    UserCallbacks* callbacks;

    ExclusiveMonitor* global_monitor = nullptr;

    static constexpr std::size_t PAGE_BITS = 12;
    static constexpr std::size_t NUM_PAGE_TABLE_ENTRIES = 1 << (32 - PAGE_BITS);
    std::array<std::uint8_t*, NUM_PAGE_TABLE_ENTRIES>* page_table = nullptr;

    std::array<std::shared_ptr<Coprocessor>, 16> coprocessors{};

    std::optional<uintptr_t> fastmem_pointer = std::nullopt;

    OptimizationFlag optimizations = all_safe_optimizations;

    std::uint32_t code_cache_size = 128 * 1024 * 1024;

    std::uint64_t page_table_pointer_mask = 0;

    std::uint32_t page_table_log2_stride = 3;

    std::optional<std::uint8_t> page_table_marked_bit = std::nullopt;

    std::optional<std::uint8_t> page_table_sign_extension = std::nullopt;

    ArchVersion arch_version = ArchVersion::v8;

    std::uint8_t processor_id = 0;

    std::uint8_t detect_misaligned_access_via_page_table = 0;

    bool unsafe_optimizations = false;

    bool absolute_offset_page_table = false;

    bool only_detect_misalignment_via_page_table_on_page_boundary = false;

    bool recompile_on_fastmem_failure = true;

    bool fastmem_exclusive_access = false;
    bool recompile_on_exclusive_fastmem_failure = true;

    bool hook_isb = false;

    bool hook_hint_instructions = false;

    bool define_unpredictable_behaviour = false;

    bool wall_clock_cntpct = false;

    bool check_halt_on_memory_access = false;

    bool enable_cycle_counting = true;

    bool always_little_endian = false;

    bool very_verbose_debugging_output = false;
};

}
}
