// SPDX-FileCopyrightText: Copyright (c) 2026 seedds (nxnative)
// SPDX-FileCopyrightText: Copyright 2026 Vortex727 (FUKKO)
// SPDX-License-Identifier: GPL-3.0-or-later AND MIT

#include "common/logging.h"
#include "core/hle/nvn/hle_call.h"
#include "core/hle/nvn/hle_runtime.h"

namespace Core::NvnHle::Hle {
namespace {

void nvInitializeGraphics(Call& c) {
    const u64 memory = c.args.NextPointer();
    const u64 size = c.args.NextU64();
    c.runtime.nv_pool_size = size;
    c.runtime.nv_initialized = true;
    LOG_INFO(Core, "[nvn] nv::InitializeGraphics(memory={:#x}, size={:#x}): the sdk's own code runs",
             memory, size);
}

void nvFinalizeGraphics(Call& c) {
    c.runtime.nv_initialized = false;
    c.runtime.nv_pool_size = 0;
}

}

void RegisterNvFunctions(Registry& registry) {
    registry.ObserveNv<&nvInitializeGraphics>("_ZN2nv18InitializeGraphicsEPvm");
    registry.ObserveNv<&nvFinalizeGraphics>("_ZN2nv16FinalizeGraphicsEv");
}

}
