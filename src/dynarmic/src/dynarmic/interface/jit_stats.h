// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstdint>

namespace Dynarmic {

/// Running totals over every JIT instance (read by the frontend's frame spike recorder).
struct JitStats {
    std::atomic<std::uint64_t> blocks_compiled{};
    std::atomic<std::uint64_t> compile_ns{}; ///< Translate, optimize and emit (x64 A64 only)
    std::atomic<std::uint64_t> fastmem_recompiles{}; ///< Blocks invalidated by a fastmem fault
    std::atomic<std::uint64_t> code_cache_full{}; ///< Whole code cache dropped because it was full
    // EDEN_JIT_COMPILE_ORIGIN=1 only: compiles of a guest PC another JIT instance (core) already
    // compiled, and of one this instance already compiled (another FPCR/mode, or after a clear).
    std::atomic<std::uint64_t> compiled_on_other_core{};
    std::atomic<std::uint64_t> compiled_again_same_core{};
    std::atomic<std::uint64_t> compiled_again_same_descriptor{}; ///< Of those, same FPCR and mode
};

inline JitStats g_jit_stats;

} // namespace Dynarmic
