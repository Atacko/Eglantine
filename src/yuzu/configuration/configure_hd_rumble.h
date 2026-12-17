// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDialog>

#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QSlider;
class QSpinBox;
class QVBoxLayout;
class QWidget;

namespace Core::HID {
class HIDCore;
}

namespace InputCommon {
struct RenHDrumOption;
}

void ShowRenHDrumNoControllerWarningOnce(QWidget* parent);

class ConfigureHdRumble : public QDialog {
    Q_OBJECT

public:
    explicit ConfigureHdRumble(Core::HID::HIDCore& hid_core_, QWidget* parent);
    ~ConfigureHdRumble() override;

    void ApplyConfiguration();

private:
    struct OptionRow {
        std::string key;
        int table_index{-1};
        int def{};
        QCheckBox* check{};
        QSlider* slider{};
        QSpinBox* spin{};
        QComboBox* combo{};
        QWidget* container{};
    };

    QWidget* CreateDeviceCard(unsigned device, bool connected);
    QWidget* CreateAdvancedRows(unsigned device);
    void AddRow(QVBoxLayout* col, bool& first, const InputCommon::RenHDrumOption& opt,
                int table_index, int def);
    void TestRumble();
    void LoadConfiguration();
    void RestoreDefaults();
    void UpdateEnabledState();

    Core::HID::HIDCore& hid_core;
    QWidget* body{};
    int test_generation{};

    std::vector<OptionRow> rows;

    QLabel* xbox_no_triggers{};
    int xbox_triggers_state{-1};
};
