// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#ifndef _WIN32

#include <signal.h>

namespace Common {

int SigAction(int signum, const struct sigaction* act, struct sigaction* oldact);

}

#endif
