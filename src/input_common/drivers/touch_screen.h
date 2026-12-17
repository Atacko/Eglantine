// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <optional>

#include "input_common/input_engine.h"

namespace InputCommon {

class TouchScreen final : public InputEngine {
public:
    explicit TouchScreen(std::string input_engine_);

    void TouchMoved(float x, float y, std::size_t finger_id);

    void TouchPressed(float x, float y, std::size_t finger_id);

    void TouchReleased(std::size_t finger_id);

    void ClearActiveFlag();

    void ReleaseInactiveTouch();

    void ReleaseAllTouch();

private:
    static constexpr std::size_t MAX_FINGER_COUNT = 16;

    struct TouchStatus {
        std::size_t finger_id{};
        bool is_enabled{};
        bool is_active{};
    };

    std::optional<std::size_t> GetIndexFromFingerId(std::size_t finger_id) const;

    std::optional<std::size_t> GetNextFreeIndex() const;

    std::array<TouchStatus, MAX_FINGER_COUNT> fingers{};
};

}
