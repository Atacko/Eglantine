// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <chrono>
#include <optional>

#include "common/common_types.h"
#include "common/logging.h"
#include "common/settings.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/service/nx2_frame_interval.h"
#include "core/memory.h"

namespace Service::Nx2FrameInterval {

/// Hyrule Warriors with hyrule_dynamic_fps: 30 fps (the split-screen interval) while 60 can't be
/// held, so slowdowns don't slow the game down; with hyrule_30fps: always 30 fps. Hands the game's
/// own value back when both are off. Called once per guest present by whichever path presents:
/// the nx2:vi2 service, or nvnQueuePresentTexture when the NVN renderer (VTX-HLE) replaces it.
class Driver {
public:
    void Update(Core::Memory::Memory& memory, const Kernel::KProcess& process,
                std::chrono::steady_clock::time_point now) {
        const u64 address = process.GetFrameIntervalAddress();
        if (address == 0) {
            return;
        }
        const u64 source = process.GetFrameIntervalSourceAddress();
        const bool locked = Settings::values.hyrule_30fps.GetValue();
        if (!locked && !Settings::values.hyrule_dynamic_fps.GetValue()) {
            if (m_game_frame_interval) {
                memory.Write32(source, *m_game_frame_interval);
                memory.Write32(address, *m_game_frame_interval);
                m_game_frame_interval.reset();
                m_controller = {};
            }
            m_locked = false;
            return;
        }
        if (!m_game_frame_interval) {
            m_game_frame_interval = memory.Read32(source);
        }
        if (locked) {
            if (!std::exchange(m_locked, true)) {
                LOG_INFO(Service, "Hyrule Warriors: 30 FPS mode");
                m_controller = {};
            }
            if (memory.Read32(address) != 2 || memory.Read32(source) != 2) {
                memory.Write32(source, 2);
                memory.Write32(address, 2);
            }
            return;
        }
        m_locked = false;
        const u32 speed = Settings::values.use_speed_limit.GetValue() ? Settings::SpeedLimit() : 100;
        const Controller::Duration nominal{1000.0 / 60.0 * 100.0 / (speed == 0 ? 100 : speed)};
        const u32 previous = m_controller.Interval();
        const u32 interval = m_controller.Update(now, nominal);
        if (interval != previous) {
            LOG_DEBUG(Service, "Hyrule Warriors frame interval {} -> {}", previous, interval);
            m_probes += previous == 2 ? 1 : 0;
        }
        m_at_two += interval == 2 ? 1 : 0;
        if (++m_presents == 600) {
            LOG_INFO(Service, "Hyrule Warriors dynamic FPS: {} of the last 600 presents at 30 fps, "
                              "{} tries at 60",
                     m_at_two, m_probes);
            m_presents = m_at_two = m_probes = 0;
        }
        if (memory.Read32(address) != interval || memory.Read32(source) != interval) {
            memory.Write32(source, interval);
            memory.Write32(address, interval);
        }
    }

private:
    Controller m_controller;
    std::optional<u32> m_game_frame_interval; ///< The game's value while Eden owns the interval
    u32 m_presents{};
    u32 m_at_two{};
    u32 m_probes{};
    bool m_locked{};
};

} // namespace Service::Nx2FrameInterval
