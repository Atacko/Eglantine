// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later


#pragma once

#include "input_common/helpers/joycon_protocol/common_protocol.h"
#include "input_common/helpers/joycon_protocol/joycon_types.h"

namespace Common::Input {
enum class DriverResult;
}

namespace InputCommon::Joycon {

class GenericProtocol final : private JoyconCommonProtocol {
public:
    explicit GenericProtocol(std::shared_ptr<JoyconHandle> handle);

    Common::Input::DriverResult EnablePassiveMode();

    Common::Input::DriverResult EnableActiveMode();

    Common::Input::DriverResult SetLowPowerMode(bool enable);

    Common::Input::DriverResult TriggersElapsed();

    Common::Input::DriverResult GetDeviceInfo(DeviceInfo& controller_type);

    Common::Input::DriverResult GetControllerType(ControllerType& controller_type);

    Common::Input::DriverResult EnableImu(bool enable);

    Common::Input::DriverResult SetImuConfig(GyroSensitivity gsen, GyroPerformance gfrec,
                                             AccelerometerSensitivity asen,
                                             AccelerometerPerformance afrec);

    Common::Input::DriverResult GetBattery(u32& battery_level);

    Common::Input::DriverResult GetColor(Color& color);

    Common::Input::DriverResult GetSerialNumber(SerialNumber& serial_number);

    Common::Input::DriverResult GetTemperature(u32& temperature);

    Common::Input::DriverResult GetVersionNumber(FirmwareVersion& version);

    Common::Input::DriverResult SetHomeLight();

    Common::Input::DriverResult SetLedBusy();

    Common::Input::DriverResult SetLedPattern(u8 leds);

    Common::Input::DriverResult SetLedBlinkPattern(u8 leds);
};
}
