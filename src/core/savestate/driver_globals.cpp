// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include "common/logging.h"
#include "core/core.h"
#include "core/hle/service/nvdrv/devices/nx2_stub_device.h"
#include "core/savestate/driver_globals.h"
#include "video_core/nx2.h"

namespace Core::SaveState::DriverGlobals {

namespace {

struct Snapshot {
    u8 nx2_driver = 0;
    u8 nx2_ampere = 0;
    u64 present_count = 0;
};

void Serialize(Common::SaveState::Archive& ar, Snapshot& s) {
    ar.Do(s.nx2_driver);
    ar.Do(s.nx2_ampere);
    ar.Do(s.present_count);
}

} // namespace

Result Save(Core::System& system, Common::SaveState::Archive& ar) {
    (void)system;
    Snapshot s{
        .nx2_driver = static_cast<u8>(Service::Nvidia::Devices::g_nx2_driver.load() ? 1 : 0),
        .nx2_ampere = static_cast<u8>(Tegra::g_nx2_ampere.load() ? 1 : 0),
        .present_count = Core::g_nx2_present_count.load(),
    };
    Serialize(ar, s);
    LOG_INFO(Core, "Save state: DRVG nx2 driver {}, ampere {}, present count {}", s.nx2_driver,
             s.nx2_ampere, s.present_count);
    return ar.Ok() ? Result::Success : Result::Corrupt;
}

Result Load(Core::System& system, Common::SaveState::Archive& ar, u32 version,
            const LoadContext& ctx) {
    (void)system;
    (void)version;
    Snapshot s{};
    Serialize(ar, s);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }
    if (!ctx.fresh_boot) {
        return Result::Success;
    }
    // On a fresh boot the game hasn't run, so nothing has switched the modes on yet.
    if (Service::Nvidia::Devices::g_nx2_driver.load() && s.nx2_driver == 0) {
        LOG_ERROR(Core, "Save state: DRVG the save has no Switch 2 driver, this boot does");
        return Result::LayoutMismatch;
    }
    if (ctx.phase == LoadPhase::Validate) {
        return Result::Success;
    }
    Service::Nvidia::Devices::g_nx2_driver = s.nx2_driver != 0;
    Tegra::g_nx2_ampere = s.nx2_ampere != 0;
    Core::g_nx2_present_count = s.present_count;
    LOG_INFO(Core, "Save state: DRVG restored nx2 driver {}, ampere {}, present count {}",
             s.nx2_driver, s.nx2_ampere, s.present_count);
    return Result::Success;
}

} // namespace Core::SaveState::DriverGlobals
