// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "core/savestate/savestate.h"

namespace Service {
class SessionRequestHandler;
}

namespace Core::SaveState::ServiceState {

inline constexpr u32 Tag = Common::SaveState::MakeTag("SVST");
inline constexpr u32 Version = 2;

Result Save(Core::System& system, Common::SaveState::Archive& ar);

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx);

class ServiceHold {
public:
    ServiceHold() = default;
    ~ServiceHold();
    ServiceHold(const ServiceHold&) = delete;
    ServiceHold& operator=(const ServiceHold&) = delete;

    [[nodiscard]] bool Acquire(Core::System& system, std::string& refusal);
    void Release();

private:
    std::vector<std::shared_ptr<Service::SessionRequestHandler>> m_held;
};

[[nodiscard]] u32 MayCreateTimingEventCount(std::string_view name);
[[nodiscard]] std::optional<u64> ExpectedTimingEvents(std::string_view name);
[[nodiscard]] bool HasPendingFinish();
void FinishNextRestore();
void ClearValidated();

}
