// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <atomic>
#include <cstdint>

namespace Dynarmic {

struct JitStats {
    std::atomic<std::uint64_t> blocks_compiled{};
    std::atomic<std::uint64_t> compile_ns{};
    std::atomic<std::uint64_t> fastmem_recompiles{};
    std::atomic<std::uint64_t> code_cache_full{};
    std::atomic<std::uint64_t> compiled_on_other_core{};
    std::atomic<std::uint64_t> compiled_again_same_core{};
    std::atomic<std::uint64_t> compiled_again_same_descriptor{};
};

inline JitStats g_jit_stats;

}
