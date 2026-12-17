// SPDX-FileCopyrightText: Copyright 2022 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later


#pragma once

#include <memory>
#include <span>
#include <vector>

#include "common/common_types.h"
#include "input_common/helpers/joycon_protocol/joycon_types.h"

namespace InputCommon::Joycon {

class JoyconCommonProtocol {
public:
    explicit JoyconCommonProtocol(std::shared_ptr<JoyconHandle> hidapi_handle_);

    void SetBlocking();

    void SetNonBlocking();

    Common::Input::DriverResult GetDeviceType(ControllerType& controller_type);

    Common::Input::DriverResult CheckDeviceAccess(SDL_hid_device_info* device);

    Common::Input::DriverResult SetReportMode(Joycon::ReportMode report_mode);

    Common::Input::DriverResult SendRawData(std::span<const u8> buffer);

    template <typename Output>
        requires std::is_trivially_copyable_v<Output>
    Common::Input::DriverResult SendData(const Output& output) {
        std::array<u8, sizeof(Output)> buffer;
        std::memcpy(buffer.data(), &output, sizeof(Output));
        return SendRawData(buffer);
    }

    Common::Input::DriverResult GetSubCommandResponse(SubCommand sub_command,
                                                      SubCommandResponse& output);

    Common::Input::DriverResult SendSubCommand(SubCommand sc, std::span<const u8> buffer,
                                               SubCommandResponse& output);

    Common::Input::DriverResult SendSubCommand(SubCommand sc, std::span<const u8> buffer);

    Common::Input::DriverResult SendMCUCommand(SubCommand sc, std::span<const u8> buffer);

    Common::Input::DriverResult SendVibrationReport(std::span<const u8> buffer);

    Common::Input::DriverResult ReadRawSPI(SpiAddress addr, std::span<u8> output);

    template <typename Output>
        requires std::is_trivially_copyable_v<Output>
    Common::Input::DriverResult ReadSPI(SpiAddress addr, Output& output) {
        std::array<u8, sizeof(Output)> buffer;
        output = {};

        const auto result = ReadRawSPI(addr, buffer);
        if (result != Common::Input::DriverResult::Success) {
            return result;
        }

        std::memcpy(&output, buffer.data(), sizeof(Output));
        return Common::Input::DriverResult::Success;
    }

    Common::Input::DriverResult EnableMCU(bool enable);

    Common::Input::DriverResult ConfigureMCU(const MCUConfig& config);

    Common::Input::DriverResult GetMCUDataResponse(ReportMode report_mode_,
                                                   MCUCommandResponse& output);

    Common::Input::DriverResult SendMCUData(ReportMode report_mode, MCUSubCommand sc,
                                            std::span<const u8> buffer, MCUCommandResponse& output);

    Common::Input::DriverResult WaitSetMCUMode(ReportMode report_mode, MCUMode mode);

    u8 CalculateMCU_CRC8(u8* buffer, u8 size) const;

private:
    u8 GetCounter();

    std::shared_ptr<JoyconHandle> hidapi_handle;
};

class ScopedSetBlocking {
public:
    explicit ScopedSetBlocking(JoyconCommonProtocol* self) : m_self{self} {
        m_self->SetBlocking();
    }

    ~ScopedSetBlocking() {
        m_self->SetNonBlocking();
    }

private:
    JoyconCommonProtocol* m_self{};
};
}
