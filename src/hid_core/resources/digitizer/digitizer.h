// SPDX-FileCopyrightText: Copyright 2018 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "hid_core/resources/controller_base.h"

namespace Service::HID {

class Digitizer final : public ControllerBase {
public:
    explicit Digitizer(Core::HID::HIDCore& hid_core_);
    ~Digitizer() override;

    void OnInit() override;

    void OnRelease() override;

    void OnUpdate(const Core::Timing::CoreTiming& core_timing) override;
};
}
