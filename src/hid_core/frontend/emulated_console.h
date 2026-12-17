// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include "common/container/unordered_map.h"

#include "common/common_funcs.h"
#include "common/common_types.h"
#include "common/input.h"
#include "common/param_package.h"
#include "common/point.h"
#include "common/vector_math.h"
#include "hid_core/frontend/motion_input.h"
#include "hid_core/hid_types.h"

namespace Core::HID {
static constexpr std::size_t MaxTouchDevices = 32;
static constexpr std::size_t MaxActiveTouchInputs = 16;

struct ConsoleMotionInfo {
    Common::Input::MotionStatus raw_status{};
    MotionInput emulated{};
};

using ConsoleMotionDevices = std::array<std::unique_ptr<Common::Input::InputDevice>, 2>;
using TouchDevices = std::array<std::unique_ptr<Common::Input::InputDevice>, MaxTouchDevices>;

using ConsoleMotionParams = std::array<Common::ParamPackage, 2>;
using TouchParams = std::array<Common::ParamPackage, MaxTouchDevices>;

using ConsoleMotionValues = ConsoleMotionInfo;
using TouchValues = std::array<Common::Input::TouchStatus, MaxTouchDevices>;

struct ConsoleMotion {
    Common::Vec<f32, 3> accel{};
    Common::Vec<f32, 3> gyro{};
    Common::Vec<f32, 3> rotation{};
    std::array<Common::Vec<f32, 3>, 3> orientation{};
    Common::Vec<f32, 4> quaternion{};
    Common::Vec<f32, 3> gyro_bias{};
    f32 verticalization_error{};
    bool is_at_rest{};
};

using TouchFingerState = std::array<TouchFinger, MaxActiveTouchInputs>;

struct ConsoleStatus {
    ConsoleMotionValues motion_values{};
    TouchValues touch_values{};

    ConsoleMotion motion_state{};
    TouchFingerState touch_state{};
};

enum class ConsoleTriggerType {
    Motion,
    Touch,
    All,
};

struct ConsoleUpdateCallback {
    std::function<void(ConsoleTriggerType)> on_change;
};

class EmulatedConsole {
public:
    explicit EmulatedConsole();
    ~EmulatedConsole();

    YUZU_NON_COPYABLE(EmulatedConsole);
    YUZU_NON_MOVEABLE(EmulatedConsole);

    void UnloadInput();

    void EnableConfiguration();

    void DisableConfiguration();

    bool IsConfiguring() const;

    void ReloadInput();

    void ReloadFromSettings();

    void SaveCurrentConfig();

    void RestoreConfig();

    Common::ParamPackage GetMotionParam() const;

    void SetMotionParam(Common::ParamPackage param);

    ConsoleMotionValues GetMotionValues() const;

    TouchValues GetTouchValues() const;

    ConsoleMotion GetMotion() const;

    TouchFingerState GetTouch() const;

    int SetCallback(ConsoleUpdateCallback update_callback);

    void DeleteCallback(int key);

private:
    void SetTouchParams();

    void SetMotion(const Common::Input::CallbackStatus& callback);

    void SetTouch(const Common::Input::CallbackStatus& callback, std::size_t index);

    std::optional<std::size_t> GetIndexFromFingerId(std::size_t finger_id) const;

    std::optional<std::size_t> GetNextFreeIndex() const;

    void TriggerOnChange(ConsoleTriggerType type);

    bool is_configuring{false};
    f32 motion_sensitivity{0.01f};

    ConsoleMotionParams motion_params;
    TouchParams touch_params;

    ConsoleMotionDevices motion_devices;
    TouchDevices touch_devices;

    mutable std::mutex mutex;
    mutable std::mutex callback_mutex;
    ::Common::unordered_map<int, ConsoleUpdateCallback> callback_list;
    int last_callback_key = 0;

    ConsoleStatus console;
};

}
