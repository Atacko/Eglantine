// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/param_package.h"
#include "common/threadsafe_queue.h"

namespace InputCommon::Polling {
enum class InputType;
}

namespace InputCommon {
class InputEngine;
struct MappingData;

class MappingFactory {
public:
    MappingFactory();

    void BeginMapping(Polling::InputType type);

    [[nodiscard]] Common::ParamPackage GetNextInput();

    void RegisterInput(const MappingData& data);

    void StopMapping();

private:
    void RegisterButton(const MappingData& data);

    void RegisterStick(const MappingData& data);

    void RegisterMotion(const MappingData& data);

    bool IsDriverValid(const MappingData& data) const;

    Common::SPSCQueue<Common::ParamPackage> input_queue;
    Polling::InputType input_type{Polling::InputType::None};
    bool is_enabled{};
    int first_axis = -1;
    int second_axis = -1;
};

}
