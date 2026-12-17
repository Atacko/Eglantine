// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

/* This file is part of the dynarmic project.
 * Copyright (c) 2018 MerryMage
 * SPDX-License-Identifier: 0BSD
 */

#pragma once

#include "common/common_types.h"

namespace Dynarmic::Common::Crypto::CRC32 {

u32 ComputeCRC32Castagnoli(u32 crc, u64 value, int length);

u32 ComputeCRC32ISO(u32 crc, u64 value, int length);

}
