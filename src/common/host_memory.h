// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <atomic>
#include <memory>
#include <optional>
#include "common/common_funcs.h"
#include "common/common_types.h"
#include "common/settings_enums.h"

namespace Common {

enum class MemoryPermission : u32 {
    Read = 1 << 0,
    Write = 1 << 1,
    ReadWrite = Read | Write,
    Execute = 1 << 2,
};
DECLARE_ENUM_FLAG_OPERATORS(MemoryPermission)

[[nodiscard]] Settings::ColdHintMode ColdHintModeInEffect();
void OverrideColdHintMode(Settings::ColdHintMode mode);

[[nodiscard]] bool MemoryIsLow();

enum class ColdHintAction { None, MarkedCold, PagedOut };

class HostMemory {
public:
    static constexpr size_t BackingViewSize = size_t{64} << 20;

    explicit HostMemory(size_t backing_size_, size_t virtual_size_);
    ~HostMemory();

    HostMemory(const HostMemory& other) = delete;
    HostMemory& operator=(const HostMemory& other) = delete;

    HostMemory(HostMemory&& other) noexcept;
    HostMemory& operator=(HostMemory&& other) noexcept;

    void Map(size_t virtual_offset, size_t host_offset, size_t length, MemoryPermission perms,
             bool separate_heap);

    void Unmap(size_t virtual_offset, size_t length, bool separate_heap);

    void Protect(size_t virtual_offset, size_t length, MemoryPermission perms);

    void EnableDirectMappedAddress();

    void ClearBackingRegion(size_t physical_offset, size_t length, u32 fill_value);

    bool PinHostRange(const void* host, size_t length);
    void UnpinHostRange(const void* host, size_t length);

    ColdHintAction HintCold(size_t physical_offset, size_t length,
                            std::optional<size_t> virtual_offset) const;
    void MarkUsed(size_t physical_offset, size_t length);

    void MarkDirty(size_t physical_offset, size_t length);

    void ForgetContents();

    [[nodiscard]] bool IsBackingHole(size_t physical_offset, size_t length) const;

    [[nodiscard]] u8* BackingBasePointer() noexcept {
        return backing_base;
    }
    [[nodiscard]] const u8* BackingBasePointer() const noexcept {
        return backing_base;
    }

    [[nodiscard]] size_t BackingSize() const noexcept {
        return backing_size;
    }

    [[nodiscard]] u8* VirtualBasePointer() noexcept {
        return virtual_base;
    }
    [[nodiscard]] const u8* VirtualBasePointer() const noexcept {
        return virtual_base;
    }

    [[nodiscard]] size_t VirtualSize() const noexcept {
        return virtual_size;
    }

    bool IsInVirtualRange(void* address) const noexcept {
        return address >= virtual_base && address < virtual_base + virtual_size;
    }

private:
    size_t backing_size{};
    size_t virtual_size{};

#if !(defined(__OPENORBIS__) || defined(__managarm__))
    class Impl;
    std::unique_ptr<Impl> impl;
#endif
    u8* backing_base{};
    u8* virtual_base{};
    size_t virtual_base_offset{};

    static constexpr size_t GranuleShift = 16;
    static constexpr u8 GranuleUsed = 1 << 0;
    static constexpr u8 GranuleDirty = 1 << 1;
    std::unique_ptr<std::atomic<u8>[]> granules;
    size_t num_granules{};
    bool fallback_buffer{false};

    class PinState;
    void PinBackingRange(size_t physical_offset, size_t length);
    void UnpinBackingRange(size_t physical_offset, size_t length);
    [[nodiscard]] bool IsBackingPinned(size_t begin, size_t end);

    std::unique_ptr<PinState> pin_state;
};

}
