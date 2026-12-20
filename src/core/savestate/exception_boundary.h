// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <thread>

namespace Core::SaveState {

std::optional<std::jthread> TryStartWorker(std::function<void()> work);

bool RunCatchingExceptions(const std::function<void()>& work, std::string& error);

}
