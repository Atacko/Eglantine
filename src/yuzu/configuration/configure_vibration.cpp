// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/settings.h"
#include "hid_core/frontend/emulated_controller.h"
#include "hid_core/hid_core.h"
#include "hid_core/hid_types.h"
#include "ui_configure_vibration.h"
#include "yuzu/configuration/configure_vibration.h"
#include "input_common/drivers/renhdrum_pad.h"
#include "yuzu/configuration/configure_hd_rumble.h"

#include <QButtonGroup>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QVBoxLayout>

ConfigureVibration::ConfigureVibration(QWidget* parent, Core::HID::HIDCore& hid_core_)
    : QDialog(parent), ui(std::make_unique<Ui::ConfigureVibration>()), hid_core{hid_core_} {
    ui->setupUi(this);

    vibration_groupboxes = {
        ui->vibrationGroupPlayer1, ui->vibrationGroupPlayer2, ui->vibrationGroupPlayer3,
        ui->vibrationGroupPlayer4, ui->vibrationGroupPlayer5, ui->vibrationGroupPlayer6,
        ui->vibrationGroupPlayer7, ui->vibrationGroupPlayer8,
    };

    vibration_spinboxes = {
        ui->vibrationSpinPlayer1, ui->vibrationSpinPlayer2, ui->vibrationSpinPlayer3,
        ui->vibrationSpinPlayer4, ui->vibrationSpinPlayer5, ui->vibrationSpinPlayer6,
        ui->vibrationSpinPlayer7, ui->vibrationSpinPlayer8,
    };

    const auto& players = Settings::values.players.GetValue();

    for (std::size_t i = 0; i < NUM_PLAYERS; ++i) {
        auto controller = hid_core.GetEmulatedControllerByIndex(i);
        Core::HID::ControllerUpdateCallback engine_callback{
            .on_change = [this,
                          i](Core::HID::ControllerTriggerType type) { VibrateController(type, i); },
            .is_npad_service = false,
        };
        controller_callback_key[i] = controller->SetCallback(engine_callback);
        vibration_groupboxes[i]->setChecked(players[i].vibration_enabled);
        vibration_spinboxes[i]->setValue(players[i].vibration_strength);
    }

    ui->checkBoxAccurateVibration->setChecked(
        Settings::values.enable_accurate_vibrations.GetValue());

    if (!Settings::IsConfiguringGlobal()) {
        ui->checkBoxAccurateVibration->setDisabled(true);
    }

    // One exclusive choice between the two rumble worlds: the accurate-vibration filter
    // only ever shaped the regular path, so it lives visibly inside the regular side,
    // greyed out while HD owns the rumble; the HD options grey out the other way.
    auto* regular_radio = new QRadioButton(tr("Regular rumble"));
    auto* hd_radio = new QRadioButton(tr("HD rumble"));
    const bool renhdrum_built = InputCommon::IsRenHDrumBuilt();
    // The per-player strengths shape both worlds, so they stay above the choice
    ui->verticalLayout->addWidget(ui->vibrationStrengthGroup);
    auto* regular_sub = new QWidget;
    auto* regular_col = new QVBoxLayout(regular_sub);
    regular_col->setContentsMargins(20, 0, 0, 0);
    regular_col->addWidget(ui->checkBoxAccurateVibration);
    auto* hd_sub = new QWidget;
    auto* hd_col = new QVBoxLayout(hd_sub);
    hd_col->setContentsMargins(20, 0, 0, 0);
    hd_col->setSpacing(6);
    auto* choice = new QButtonGroup(this);
    choice->addButton(regular_radio);
    choice->addButton(hd_radio);
    const auto apply_choice = [regular_radio, regular_sub, hd_radio, hd_sub] {
        regular_sub->setEnabled(regular_radio->isChecked());
        hd_sub->setEnabled(hd_radio->isChecked());
    };
    const bool hd_from_config = renhdrum_built && Settings::values.hd_rumble_enabled.GetValue();
    regular_radio->setChecked(!hd_from_config);
    hd_radio->setChecked(hd_from_config);
    apply_choice();
    connect(regular_radio, &QRadioButton::toggled, regular_sub, apply_choice);
    connect(hd_radio, &QRadioButton::toggled, hd_sub, apply_choice);
    if (renhdrum_built) {
        // Preview the selected mode so the controller and the HD test use it immediately.
        connect(hd_radio, &QRadioButton::toggled, this, [this](bool on) {
            Settings::values.hd_rumble_enabled.SetValue(on);
            if (on) {
                ShowRenHDrumNoControllerWarningOnce(this);
            }
        });
        connect(this, &QDialog::rejected, this, [hd_from_config] {
            Settings::values.hd_rumble_enabled.SetValue(hd_from_config);
        });
    }
    ui->verticalLayout->addWidget(regular_radio);
    ui->verticalLayout->addWidget(regular_sub);
    ui->verticalLayout->addWidget(hd_radio);
    ui->verticalLayout->addWidget(hd_sub);
    hd_radio->setVisible(renhdrum_built);
    hd_sub->setVisible(renhdrum_built);
    ui->verticalLayout->addStretch();

    auto* hd_rumble_button = new QPushButton(tr("RenHDrum settings"));
    hd_rumble_button->setToolTip(
        tr("HD Rumble for Pro Controller / Joy-Con and DualSense haptics (RenHDrum)."));
    connect(hd_rumble_button, &QPushButton::clicked, this, [this] {
        ConfigureHdRumble dialog(hid_core, this);
        if (dialog.exec() == QDialog::Accepted) {
            dialog.ApplyConfiguration();
        }
    });
    hd_col->addWidget(hd_rumble_button);

    // The 15 ms packet filter above is bypassed while HD Rumble is on (renhdrum_pad paces the
    // packets itself), so say so where the checkbox is, not only in the HD Rumble dialog.
    if (renhdrum_built) {
        ui->checkBoxAccurateVibration->setToolTip(
            tr("Not used while HD Rumble is on: the HD Rumble engine paces packets itself.\n"
               "Otherwise, off drops vibrations that arrive less than 15 ms apart."));
    }

    RetranslateUI();
}

ConfigureVibration::~ConfigureVibration() {
    StopVibrations();

    for (std::size_t i = 0; i < NUM_PLAYERS; ++i) {
        auto controller = hid_core.GetEmulatedControllerByIndex(i);
        controller->DeleteCallback(controller_callback_key[i]);
    }
};

void ConfigureVibration::ApplyConfiguration() {
    auto& players = Settings::values.players.GetValue();

    for (std::size_t i = 0; i < NUM_PLAYERS; ++i) {
        players[i].vibration_enabled = vibration_groupboxes[i]->isChecked();
        players[i].vibration_strength = vibration_spinboxes[i]->value();
    }

    Settings::values.enable_accurate_vibrations.SetValue(
        ui->checkBoxAccurateVibration->isChecked());
}

void ConfigureVibration::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange) {
        RetranslateUI();
    }

    QDialog::changeEvent(event);
}

void ConfigureVibration::RetranslateUI() {
    ui->retranslateUi(this);
}

void ConfigureVibration::VibrateController(Core::HID::ControllerTriggerType type,
                                           std::size_t player_index) {
    if (type != Core::HID::ControllerTriggerType::Button) {
        return;
    }

    auto& player = Settings::values.players.GetValue()[player_index];
    auto controller = hid_core.GetEmulatedControllerByIndex(player_index);
    const int vibration_strength = vibration_spinboxes[player_index]->value();
    const auto& buttons = controller->GetButtonsValues();

    bool button_is_pressed = false;
    for (std::size_t i = 0; i < buttons.size(); ++i) {
        if (buttons[i].value) {
            button_is_pressed = true;
            break;
        }
    }

    if (!button_is_pressed) {
        StopVibrations();
        return;
    }

    const bool old_vibration_enabled = player.vibration_enabled;
    const int old_vibration_strength = player.vibration_strength;
    player.vibration_enabled = true;
    player.vibration_strength = vibration_strength;

    const Core::HID::VibrationValue vibration{
        .low_amplitude = 1.0f,
        .low_frequency = 160.0f,
        .high_amplitude = 1.0f,
        .high_frequency = 320.0f,
    };
    controller->SetVibration(Core::HID::DeviceIndex::Left, vibration);
    controller->SetVibration(Core::HID::DeviceIndex::Right, vibration);

    // Restore previous values
    player.vibration_enabled = old_vibration_enabled;
    player.vibration_strength = old_vibration_strength;
}

void ConfigureVibration::StopVibrations() {
    for (std::size_t i = 0; i < NUM_PLAYERS; ++i) {
        auto controller = hid_core.GetEmulatedControllerByIndex(i);
        controller->SetVibration(Core::HID::DeviceIndex::Left, Core::HID::DEFAULT_VIBRATION_VALUE);
        controller->SetVibration(Core::HID::DeviceIndex::Right, Core::HID::DEFAULT_VIBRATION_VALUE);
    }
}
