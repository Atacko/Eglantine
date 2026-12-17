// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later


#pragma once

#include <vector>

#include "input_common/helpers/joycon_protocol/common_protocol.h"

namespace Common::Input {
enum class DriverResult;
}

namespace InputCommon::Joycon {
struct JoyStickCalibration;
struct IMUCalibration;
struct JoyconHandle;
}

namespace InputCommon::Joycon {

class CalibrationProtocol final : private JoyconCommonProtocol {
public:
    explicit CalibrationProtocol(std::shared_ptr<JoyconHandle> handle);

    Common::Input::DriverResult GetLeftJoyStickCalibration(JoyStickCalibration& calibration);

    Common::Input::DriverResult GetRightJoyStickCalibration(JoyStickCalibration& calibration);

    Common::Input::DriverResult GetImuCalibration(MotionCalibration& calibration);

    Common::Input::DriverResult GetRingCalibration(RingCalibration& calibration, s16 current_value);

private:
    Common::Input::DriverResult HasUserCalibration(SpiAddress address, bool& has_user_calibration);

    u16 GetXAxisCalibrationValue(std::span<u8> block) const;

    u16 GetYAxisCalibrationValue(std::span<u8> block) const;

    void ValidateCalibration(JoyStickCalibration& calibration);

    void ValidateCalibration(MotionCalibration& calibration);

    u16 ValidateValue(u16 value, u16 default_value) const;

    s16 ValidateValue(s16 value, s16 default_value) const;

    s16 ring_data_max = 0;
    s16 ring_data_default = 0;
    s16 ring_data_min = 0;
};

}
