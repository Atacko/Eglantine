// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <set>
#include <string>
#include <utility>
#include <vector>
#include <QDialog>

class ControllerNavigation;
class QCheckBox;
class QGridLayout;
class QPushButton;

namespace Core::HID {
class HIDCore;
}

namespace Settings {
struct GamePreset;
}

class RecommendedSettingsList : public QWidget {
    Q_OBJECT

public:
    explicit RecommendedSettingsList(const Settings::GamePreset& preset,
                                     QWidget* parent = nullptr);
    ~RecommendedSettingsList() override;

    void Refresh();

    std::set<std::string> SelectedKeys() const;
    bool HasChanges() const;
    void SetAllChecked(bool checked);

signals:
    void SelectionChanged();

private:
    const Settings::GamePreset& preset;
    QGridLayout* grid = nullptr;
    std::vector<std::pair<std::string, QCheckBox*>> rows;
};

class RecommendedSettingsDialog : public QDialog {
    Q_OBJECT

public:
    enum Choice { Apply = QDialog::Accepted, Keep = QDialog::Accepted + 1 };

    explicit RecommendedSettingsDialog(const Settings::GamePreset& preset, bool can_save,
                                       Core::HID::HIDCore& hid_core, QWidget* parent = nullptr);
    ~RecommendedSettingsDialog() override;

    std::set<std::string> SelectedKeys() const;
    bool SaveForGame() const;
    bool SkipPrompt() const;

private:
    void UpdateApplyButton();

    RecommendedSettingsList* table = nullptr;
    QCheckBox* save_for_game = nullptr;
    QCheckBox* skip_prompt = nullptr;
    QPushButton* apply_button = nullptr;
    ControllerNavigation* controller_navigation = nullptr;
};
