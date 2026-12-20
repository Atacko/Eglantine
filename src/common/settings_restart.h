// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <initializer_list>
#include <map>
#include <string>
#include <vector>

#include "common/settings_common.h"

namespace Settings {

struct SettingFingerprint {
    std::string value;
    RestartRequirement restart{RestartRequirement::None};
};

using SettingsSnapshot = std::map<std::string, SettingFingerprint>;

struct RestartChanges {
    bool emulator_restart{};
    bool game_restart{};
    std::vector<std::string> changed;

    [[nodiscard]] bool Empty() const {
        return changed.empty();
    }

    [[nodiscard]] bool RequiresEmulatorRestart() const {
        return emulator_restart;
    }

    [[nodiscard]] bool RequiresGameRestart() const {
        return game_restart;
    }

    [[nodiscard]] bool RequiresAnyRestart() const {
        return emulator_restart || game_restart;
    }
};

void CaptureSettings(SettingsSnapshot& snapshot, const Linkage& linkage);
SettingsSnapshot CaptureSettings(std::initializer_list<const Linkage*> linkages);
void CaptureSettingValue(SettingsSnapshot& snapshot, std::string key, std::string value,
                         RestartRequirement restart);
[[nodiscard]] RestartChanges CompareSettings(const SettingsSnapshot& before,
                                             const SettingsSnapshot& after);

}
