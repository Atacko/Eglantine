// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2020 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"
#include "common/vector_math.h"

namespace Core::HID {

class MotionInput {
public:
    static constexpr float ThresholdLoose = 0.01f;
    static constexpr float ThresholdStandard = 0.007f;
    static constexpr float ThresholdTight = 0.002f;

    static constexpr float IsAtRestRelaxed = 0.05f;
    static constexpr float IsAtRestLoose = 0.02f;
    static constexpr float IsAtRestStandard = 0.01f;
    static constexpr float IsAtRestTight = 0.005f;

    static constexpr float GyroMaxValue = 5.0f;
    static constexpr float AccelMaxValue = 7.0f;

    static constexpr std::size_t CalibrationSamples = 300;

    explicit MotionInput();

    MotionInput(const MotionInput&) = default;
    MotionInput& operator=(const MotionInput&) = default;

    MotionInput(MotionInput&&) = default;
    MotionInput& operator=(MotionInput&&) = default;

    void SetPID(f32 new_kp, f32 new_ki, f32 new_kd);
    void SetAcceleration(const Common::Vec<f32, 3>& acceleration);
    void SetGyroscope(const Common::Vec<f32, 3>& gyroscope);
    void SetQuaternion(const Common::Vec<f32, 4>& quaternion);
    void SetEulerAngles(const Common::Vec<f32, 3>& euler_angles);
    void SetGyroBias(const Common::Vec<f32, 3>& bias);
    void SetGyroThreshold(f32 threshold);

    void SetUserGyroThreshold(f32 threshold);

    void EnableReset(bool reset);
    void ResetRotations();
    void ResetQuaternion();

    void UpdateRotation(u64 elapsed_time);
    void UpdateOrientation(u64 elapsed_time);

    void Calibrate();

    [[nodiscard]] std::array<Common::Vec<f32, 3>, 3> GetOrientation() const;
    [[nodiscard]] Common::Vec<f32, 3> GetAcceleration() const;
    [[nodiscard]] Common::Vec<f32, 3> GetGyroscope() const;
    [[nodiscard]] Common::Vec<f32, 3> GetGyroBias() const;
    [[nodiscard]] Common::Vec<f32, 3> GetRotations() const;
    [[nodiscard]] Common::Vec<f32, 4> GetQuaternion() const;
    [[nodiscard]] Common::Vec<f32, 3> GetEulerAngles() const;

    [[nodiscard]] bool IsMoving(f32 sensitivity) const;
    [[nodiscard]] bool IsCalibrated(f32 sensitivity) const;

private:
    void StopCalibration();
    void ResetOrientation();
    void SetOrientationFromAccelerometer();

    f32 kp;
    f32 ki;
    f32 kd;

    Common::Vec<f32, 3> real_error;
    Common::Vec<f32, 3> integral_error;
    Common::Vec<f32, 3> derivative_error;

    Common::Vec<f32, 4> quat;

    Common::Vec<f32, 3> rotations;

    Common::Vec<f32, 3> accel;

    Common::Vec<f32, 3> gyro;

    Common::Vec<f32, 3> gyro_bias;

    f32 gyro_threshold = 0.0f;

    f32 user_gyro_threshold = 0.0f;

    u32 reset_counter = 0;

    bool reset_enabled = true;

    bool only_accelerometer = true;

    bool calibration_mode = false;

    std::size_t calibration_counter = 0;
};

}
