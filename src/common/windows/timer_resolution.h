// SPDX-FileCopyrightText: Copyright 2023 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <chrono>

namespace Common::Windows {

std::chrono::nanoseconds GetMinimumTimerResolution();

std::chrono::nanoseconds GetMaximumTimerResolution();

std::chrono::nanoseconds GetCurrentTimerResolution();

std::chrono::nanoseconds SetCurrentTimerResolution(std::chrono::nanoseconds timer_resolution);

std::chrono::nanoseconds SetCurrentTimerResolutionToMaximum();

void SleepForOneTick();

}
