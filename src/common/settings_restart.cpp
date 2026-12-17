// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <utility>

#include "common/settings_restart.h"

namespace Settings {

void CaptureSettings(SettingsSnapshot& snapshot, const Linkage& linkage) {
    for (const auto& entry : linkage.by_category) {
        for (const BasicSetting* const setting : entry.second) {
            CaptureSettingValue(snapshot, setting->GetLabel(), setting->ToString(), setting->Restart());
        }
    }
}

SettingsSnapshot CaptureSettings(std::initializer_list<const Linkage*> linkages) {
    SettingsSnapshot snapshot;
    for (const Linkage* const linkage : linkages) {
        CaptureSettings(snapshot, *linkage);
    }
    return snapshot;
}

void CaptureSettingValue(SettingsSnapshot& snapshot, std::string key, std::string value,
                         RestartRequirement restart) {
    snapshot.insert_or_assign(std::move(key), SettingFingerprint{std::move(value), restart});
}

RestartChanges CompareSettings(const SettingsSnapshot& before, const SettingsSnapshot& after) {
    RestartChanges changes;
    for (const auto& [key, current] : after) {
        if (current.restart == RestartRequirement::None) {
            continue;
        }
        const auto previous = before.find(key);
        if (previous != before.end() && previous->second.value == current.value) {
            continue;
        }
        changes.changed.push_back(key);
        if (current.restart == RestartRequirement::Emulator) {
            changes.emulator_restart = true;
        } else {
            changes.game_restart = true;
        }
    }
    return changes;
}

}
