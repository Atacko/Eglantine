// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

namespace Common::Input {
struct CallbackStatus;
enum class BatteryLevel : u32;
using BatteryStatus = BatteryLevel;
struct AnalogStatus;
struct ButtonStatus;
struct MotionStatus;
struct StickStatus;
struct TouchStatus;
struct TriggerStatus;
};

namespace Core::HID {

Common::Input::BatteryStatus TransformToBattery(const Common::Input::CallbackStatus& callback);

Common::Input::ButtonStatus TransformToButton(const Common::Input::CallbackStatus& callback);

Common::Input::MotionStatus TransformToMotion(const Common::Input::CallbackStatus& callback);

Common::Input::StickStatus TransformToStick(const Common::Input::CallbackStatus& callback);

Common::Input::TouchStatus TransformToTouch(const Common::Input::CallbackStatus& callback);

Common::Input::TriggerStatus TransformToTrigger(const Common::Input::CallbackStatus& callback);

Common::Input::AnalogStatus TransformToAnalog(const Common::Input::CallbackStatus& callback);

Common::Input::CameraStatus TransformToCamera(const Common::Input::CallbackStatus& callback);

Common::Input::NfcStatus TransformToNfc(const Common::Input::CallbackStatus& callback);

Common::Input::BodyColorStatus TransformToColor(const Common::Input::CallbackStatus& callback);

void SanitizeAnalog(Common::Input::AnalogStatus& analog, bool clamp_value);

void SanitizeStick(Common::Input::AnalogStatus& analog_x, Common::Input::AnalogStatus& analog_y,
                   bool clamp_value);

}
