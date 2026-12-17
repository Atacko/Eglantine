// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "dynarmic/interface/optimization_flags.h"

namespace Dynarmic {
class ExclusiveMonitor;
}

namespace Dynarmic {
namespace A64 {

using VAddr = std::uint64_t;

using Vector = std::array<std::uint64_t, 2>;
static_assert(sizeof(Vector) == sizeof(std::uint64_t) * 2, "Vector must be 128 bits in size");

enum class Exception {
    UnallocatedEncoding,
    ReservedValue,
    UnpredictableInstruction,
    WaitForInterrupt,
    WaitForEvent,
    SendEvent,
    SendEventLocal,
    Yield,
    Breakpoint,
    NoExecuteFault,
};

enum class DataCacheOperation {
    CleanAndInvalidateBySetWay,
    CleanAndInvalidateByVAToPoC,
    CleanBySetWay,
    CleanByVAToPoC,
    CleanByVAToPoU,
    CleanByVAToPoP,
    InvalidateBySetWay,
    InvalidateByVAToPoC,
    ZeroByVA,
};

enum class InstructionCacheOperation {
    InvalidateByVAToPoU,
    InvalidateAllToPoU,
    InvalidateAllToPoUInnerSharable
};

struct UserCallbacks {
    virtual ~UserCallbacks() = default;

    virtual std::optional<std::uint32_t> MemoryReadCode(VAddr vaddr) {
        return std::uint32_t(MemoryRead(vaddr, sizeof(std::uint32_t)));
    }

    virtual std::uint64_t MemoryRead(VAddr vaddr, std::size_t size) = 0;
    virtual Vector MemoryRead128(VAddr vaddr) = 0;

    virtual void MemoryWrite(VAddr vaddr, std::uint64_t value, std::size_t size) = 0;
    virtual void MemoryWrite128(VAddr vaddr, Vector value) = 0;

    virtual bool MemoryWriteExclusive8(VAddr , std::uint8_t , std::uint8_t ) { return false; }
    virtual bool MemoryWriteExclusive16(VAddr , std::uint16_t , std::uint16_t ) { return false; }
    virtual bool MemoryWriteExclusive32(VAddr , std::uint32_t , std::uint32_t ) { return false; }
    virtual bool MemoryWriteExclusive64(VAddr , std::uint64_t , std::uint64_t ) { return false; }
    virtual bool MemoryWriteExclusive128(VAddr , Vector , Vector ) { return false; }

    virtual bool IsReadOnlyMemory(VAddr ) { return false; }

    virtual void CallSVC(std::uint32_t swi) = 0;

    virtual void ExceptionRaised(VAddr pc, Exception exception) = 0;
    virtual void DataCacheOperationRaised(DataCacheOperation , VAddr ) {}
    virtual void InstructionCacheOperationRaised(InstructionCacheOperation , VAddr ) {}
    virtual void InstructionSynchronizationBarrierRaised() {}

    virtual void AddTicks(std::uint64_t ticks) = 0;
    virtual std::uint64_t GetTicksRemaining() = 0;
    virtual std::uint64_t GetCNTPCT() = 0;
};

struct UserConfig {
    std::optional<std::uintptr_t> fastmem_pointer = std::nullopt;

    UserCallbacks* callbacks;

    ExclusiveMonitor* global_monitor = nullptr;

    const std::uint64_t* tpidrro_el0 = nullptr;

    std::uint64_t* tpidr_el0 = nullptr;

    void** page_table = nullptr;

    OptimizationFlag optimizations = all_safe_optimizations;

    std::uint32_t page_table_address_space_bits = 36;

    std::uint64_t page_table_pointer_mask = 0;

    std::uint32_t page_table_log2_stride = 3;

    std::optional<std::uint8_t> page_table_marked_bit = std::nullopt;

    std::optional<std::uint8_t> page_table_sign_extension = std::nullopt;

    std::uint32_t cntfrq_el0 = 600000000;

    std::uint32_t ctr_el0 = 0x8444c004;

    std::uint32_t dczid_el0 = 4;

    std::uint32_t fastmem_address_space_bits = 36;

    std::uint32_t code_cache_size = 128 * 1024 * 1024;

    std::uint8_t detect_misaligned_access_via_page_table = 0;

    std::uint8_t processor_id = 0;

    bool unsafe_optimizations = false;

    bool hook_data_cache_operations = false;

    bool hook_isb = false;

    bool hook_hint_instructions = false;

    bool silently_mirror_page_table = true;

    bool absolute_offset_page_table = false;

    bool only_detect_misalignment_via_page_table_on_page_boundary = false;

    bool recompile_on_fastmem_failure = true;

    bool silently_mirror_fastmem = true;

    bool fastmem_exclusive_access = false;
    bool recompile_on_exclusive_fastmem_failure = true;

    bool define_unpredictable_behaviour = false;

    bool wall_clock_cntpct = false;
    std::uint64_t inline_cntpct_tsc_base = 0;
    const std::uint64_t* inline_cntpct_tsc_base_ptr = nullptr;
    std::uint64_t inline_cntpct_tsc_factor = 0;

    bool check_halt_on_memory_access = false;

    bool enable_cycle_counting = true;

    bool compile_origin_diagnostics = false;

    bool very_verbose_debugging_output = false;

    inline bool HasOptimization(OptimizationFlag f) const {
        if (!unsafe_optimizations) {
            f &= all_safe_optimizations;
        }
        return (f & optimizations) != no_optimizations;
    }
};

}
}
