// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/common_types.h"
#include "hid_core/hidbus/hidbus_base.h"

namespace Core::HID {
class EmulatedController;
}

namespace Service::HID {

class Starlink final : public HidbusBase {
public:
    explicit Starlink(Core::System& system_, KernelHelpers::ServiceContext& service_context_);
    ~Starlink() override;

    void OnInit() override;

    void OnRelease() override;

    void OnUpdate() override;

    u8 GetDeviceId() const override;

    bool SetCommand(std::span<const u8> data) override;

    u64 GetReply(std::span<u8> out_data) const override;
};

}
