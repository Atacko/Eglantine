/* This file is part of the dynarmic project.
 * Copyright (c) 2021 MerryMage
 * SPDX-License-Identifier: 0BSD
 */
#pragma once

#include <cstdint>
#include <optional>

namespace Dynarmic::A32 {

using VAddr = std::uint32_t;

class IREmitter;

struct TranslateCallbacks {
    virtual std::optional<std::uint32_t> MemoryReadCode(VAddr vaddr) = 0;

    virtual bool PreCodeReadHook(bool is_thumb, VAddr pc, A32::IREmitter& ir) = 0;

    virtual void PreCodeTranslationHook(bool is_thumb, VAddr pc, A32::IREmitter& ir) = 0;

    virtual std::uint64_t GetTicksForCode(bool is_thumb, VAddr vaddr, std::uint32_t instruction) = 0;
};

}
