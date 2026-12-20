// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2019 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <cstddef>
#include <vector>

#include "core/hle/kernel/k_typed_address.h"

namespace Kernel {

struct CodeSet final {
    struct Segment final {
        std::size_t offset = 0;

        KProcessAddress addr = 0;

        u32 size = 0;
    };

    explicit CodeSet();
    ~CodeSet();

    CodeSet(const CodeSet&) = delete;
    CodeSet& operator=(const CodeSet&) = delete;

    CodeSet(CodeSet&&) = default;
    CodeSet& operator=(CodeSet&&) = default;

    Segment& CodeSegment() {
        return segments[0];
    }

    const Segment& CodeSegment() const {
        return segments[0];
    }

    Segment& RODataSegment() {
        return segments[1];
    }

    const Segment& RODataSegment() const {
        return segments[1];
    }

    Segment& DataSegment() {
        return segments[2];
    }

    const Segment& DataSegment() const {
        return segments[2];
    }

#ifdef HAS_NCE
    Segment& PatchSegment() {
        return patch_segment;
    }

    const Segment& PatchSegment() const {
        return patch_segment;
    }

    Segment& PostPatchSegment() {
        return post_patch_segment;
    }

    const Segment& PostPatchSegment() const {
        return post_patch_segment;
    }
#endif

    std::vector<u8> memory;
    std::array<Segment, 3> segments;

#ifdef HAS_NCE
    Segment patch_segment;
    Segment post_patch_segment;
#endif

    KProcessAddress entrypoint = 0;
};

}
