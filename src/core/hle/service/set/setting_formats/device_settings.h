// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <cstddef>

#include "common/common_types.h"
#include "common/vector_math.h"
#include "core/hle/service/set/settings_types.h"

namespace Service::Set {
struct DeviceSettings {
    INSERT_PADDING_BYTES(0x10);

    std::array<u8, 0x18> ptm_battery_lot;
    std::array<u8, 0x18> ptm_fuel_gauge_parameter;
    u8 ptm_battery_version;
    u32 ptm_cycle_count_reliability;
    INSERT_PADDING_BYTES(0x48);

    std::array<u8, 0x10> analog_user_stick_calibration_l;
    std::array<u8, 0x10> analog_user_stick_calibration_r;
    INSERT_PADDING_BYTES(0x20);

    Common::Vec<f32, 3> console_six_axis_sensor_acceleration_bias;
    Common::Vec<f32, 3> console_six_axis_sensor_angular_velocity_bias;
    std::array<u8, 0x24> console_six_axis_sensor_acceleration_gain;
    std::array<u8, 0x24> console_six_axis_sensor_angular_velocity_gain;
    Common::Vec<f32, 3> console_six_axis_sensor_angular_velocity_time_bias;
    std::array<u8, 0x24> console_six_axis_sensor_angular_acceleration;
};
static_assert(offsetof(DeviceSettings, ptm_battery_lot) == 0x10);
static_assert(offsetof(DeviceSettings, ptm_cycle_count_reliability) == 0x44);
static_assert(offsetof(DeviceSettings, analog_user_stick_calibration_l) == 0x90);
static_assert(offsetof(DeviceSettings, console_six_axis_sensor_acceleration_bias) == 0xD0);
static_assert(offsetof(DeviceSettings, console_six_axis_sensor_angular_acceleration) == 0x13C);
static_assert(sizeof(DeviceSettings) == 0x160, "DeviceSettings has the wrong size!");

DeviceSettings DefaultDeviceSettings();

}
