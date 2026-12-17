// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/intrusive_red_black_tree.h"

namespace Kernel {

class KernelCore;
class KTimerTask : public Common::IntrusiveRedBlackTreeBaseNode<KTimerTask> {
public:
    static constexpr int Compare(const KTimerTask& lhs, const KTimerTask& rhs) {
        if (lhs.GetTime() < rhs.GetTime()) {
            return -1;
        } else {
            return 1;
        }
    }

    constexpr explicit KTimerTask() = default;

    constexpr void SetTime(s64 t) {
        m_time = t;
    }

    constexpr s64 GetTime() const {
        return m_time;
    }

    void OnTimer(KernelCore& kernel);

private:
    s64 m_time{};
};

}
