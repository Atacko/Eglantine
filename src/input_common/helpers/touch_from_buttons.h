// SPDX-FileCopyrightText: 2020 Citra Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/input.h"

namespace InputCommon {

class TouchFromButton final : public Common::Input::Factory<Common::Input::InputDevice> {
public:
    std::unique_ptr<Common::Input::InputDevice> Create(const Common::ParamPackage& params) override;
};

}
