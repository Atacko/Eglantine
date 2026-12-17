// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once


#include <atomic>

#include "common/common_types.h"

namespace Core::Trace {

using InvalidateHook = void (*)(u64 address, u64 size);
inline std::atomic<InvalidateHook> g_invalidate_hook{nullptr};

}
