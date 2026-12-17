// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <thread>
#include <chrono>

#include "common/steady_clock.h"
#include "common/polyfill_thread.h"
#include "common/vector_math.h"
#include "input_common/input_engine.h"

namespace InputCommon {

enum class MouseButton {
    Left,
    Right,
    Wheel,
    Backward,
    Forward,
    Task,
    Extra,
    Undefined,
};

class Mouse final : public InputEngine {
public:
    explicit Mouse(std::string input_engine_);

    void Move(int x, int y, int center_x, int center_y);

    void MouseMove(f32 touch_x, f32 touch_y);

    void TouchMove(f32 touch_x, f32 touch_y);

    void PressButton(int x, int y, MouseButton button);

    void PressMouseButton(MouseButton button);

    void PressTouchButton(f32 touch_x, f32 touch_y, MouseButton button);

    void ReleaseButton(MouseButton button);

    void MouseWheelChange(int x, int y);

    void ReleaseAllButtons();

    void NotifyChanged();

    std::vector<Common::ParamPackage> GetInputDevices() const override;
    AnalogMapping GetAnalogMappingForDevice(const Common::ParamPackage& params) override;
    Common::Input::ButtonNames GetUIName(const Common::ParamPackage& params) const override;

private:
    void UpdateStickInput(Common::SteadyClock::time_point timestamp);
    void UpdateMotionInput(Common::SteadyClock::time_point timestamp);
    bool IsMousePanningEnabled();

    Common::Input::ButtonNames GetUIButtonName(const Common::ParamPackage& params) const;

    Common::Vec<int, 2> mouse_origin;
    Common::Vec<int, 2> last_mouse_position;
    Common::Vec<float, 2> last_mouse_change;
    Common::Vec<float, 3> last_motion_change;
    Common::Vec<int, 2> wheel_position;
    Common::SteadyClock::time_point last_notify_timestamp{};
    bool button_pressed = false;
};

}
