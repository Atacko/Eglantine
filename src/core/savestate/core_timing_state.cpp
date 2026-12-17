// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <utility>

#include <string>

#include "common/cpu_features.h"
#include "common/logging.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/savestate/core_timing_state.h"
#include "core/savestate/savestate.h"
#include "core/savestate/service_inventory.h"
#include "core/savestate/service_state.h"

namespace Core::SaveState::CoreTimingState {

namespace {

using Common::SaveState::Archive;

// Minimum serialized bytes per EventSnapshot: u64 string length + instance_index + time +
// fifo_order + reschedule_time.
constexpr size_t MinSerializedEventBytes =
    sizeof(u64) + sizeof(u32) + sizeof(s64) + sizeof(u64) + sizeof(s64);

Result SerializeSnapshot(Archive& ar, Core::Timing::TimingStateSnapshot& snapshot, u32 version,
                         s64& wall_time_ns) {
    if (version >= 2) {
        // v2: the host-clock time of the save (multicore CoreTiming and the guest counter run on
        // it), so a fresh boot can carry on from it.
        ar.Do(wall_time_ns);
    }
    ar.Do(snapshot.cpu_ticks);
    ar.Do(snapshot.downcount);
    ar.Do(snapshot.global_timer);
    ar.Do(snapshot.event_fifo_id);
    ar.Do(snapshot.pause_end_time);

    u64 event_count = snapshot.events.size();
    ar.Do(event_count);
    if (!ar.Ok()) {
        return Result::Corrupt;
    }

    if (ar.IsReading()) {
        if (event_count > ar.Remaining() / MinSerializedEventBytes) {
            ar.Fail("CoreTiming event count exceeds the remaining data");
            return Result::Corrupt;
        }
        snapshot.events.resize(static_cast<size_t>(event_count));
    }

    for (auto& evt : snapshot.events) {
        ar.Do(evt.name);
        ar.Do(evt.instance_index);
        ar.Do(evt.time);
        ar.Do(evt.fifo_order);
        ar.Do(evt.reschedule_time);
        if (ar.IsReading() && ar.Ok() && evt.reschedule_time < 0) {
            ar.Fail("CoreTiming event has negative reschedule time");
            return Result::Corrupt;
        }
    }

    return ar.Ok() ? Result::Success : Result::Corrupt;
}

} // namespace

Result Save(Core::System& system, Archive& ar) {
    Core::Timing::TimingStateSnapshot snapshot = system.CoreTiming().CaptureState();
    s64 wall_time_ns = SaveStartWallTimeNs();
    if (wall_time_ns == 0) {
        wall_time_ns = Common::g_wall_clock.GetTimeNS().count();
    }
    const Result result = SerializeSnapshot(ar, snapshot, Version, wall_time_ns);
    if (result == Result::Success) {
        LOG_INFO(Core, "Save state: CoreTiming cpu_ticks={}, {} pending events", snapshot.cpu_ticks,
                 snapshot.events.size());
    }
    return result;
}

namespace {
s64 g_applied_at_ns = 0;
} // namespace

s64 TakeClockAppliedAtNs() {
    return std::exchange(g_applied_at_ns, 0);
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    (void)version;

    Core::Timing::TimingStateSnapshot snapshot{};
    s64 wall_time_ns = 0;
    if (const Result result = SerializeSnapshot(ar, snapshot, version, wall_time_ns);
        result != Result::Success) {
        return result;
    }
    // Multicore CoreTiming runs on the host clock, which a fresh boot starts again near zero:
    // the saved event times (and the guest counter the game saw) are that far ahead of it.
    const bool host_timed = system.CoreTiming().IsMulticore();
    const s64 now_ns = Common::g_wall_clock.GetTimeNS().count();
    if (host_timed) {
        if (ctx.fresh_boot && version < 2) {
            LOG_ERROR(Core, "Save state: CoreTiming v1 has no saved host time for a fresh boot");
            return Result::Unsupported;
        }
        if (wall_time_ns > now_ns && !Common::g_wall_clock.IsNative()) {
            LOG_ERROR(Core, "Save state: CoreTiming the host clock can't be moved forward to the "
                            "saved time on this machine");
            return Result::Unsupported;
        }
    }

    for (const auto& evt : snapshot.events) {
        if (!Core::Timing::CoreTiming::FindEventType(evt.name, evt.instance_index)) {
            if (ctx.fresh_boot && (ServiceInventory::MayCreateTimingEvent(evt.name) ||
                                   ServiceState::MayCreateTimingEvent(evt.name))) {
                continue;
            }
            LOG_ERROR(Core, "Save state: CoreTiming event '{}' (#{}) is not registered", evt.name,
                      evt.instance_index);
            return Result::LayoutMismatch;
        }
    }

    if (ctx.phase == LoadPhase::Validate) {
        return Result::Success;
    }

    if (host_timed && wall_time_ns > now_ns) {
        const std::chrono::nanoseconds ahead{wall_time_ns - now_ns};
        if (!Common::g_wall_clock.AdvanceForSaveState(ahead)) {
            LOG_ERROR(Core, "Save state: CoreTiming couldn't move the host clock forward");
            return Result::Unsupported;
        }
        LOG_INFO(Core, "Save state: CoreTiming moved the host clock {} ms forward to the saved time",
                 ahead.count() / 1'000'000);
    }

    if (host_timed && now_ns > wall_time_ns && wall_time_ns > 0) {
        // The clock may be ahead from an earlier session or while the game played on. Put it
        // back at the saved time so the restored events and the guest counter line up again.
        const std::chrono::nanoseconds behind{now_ns - wall_time_ns};
        if (Common::g_wall_clock.RewindForSaveState(behind)) {
            LOG_INFO(Core, "Save state: CoreTiming moved the host clock {} ms back to the saved time",
                     behind.count() / 1'000'000);
        } else {
            LOG_WARNING(Core, "Save state: CoreTiming can't move the host clock back; the game "
                              "sees {} ms pass", behind.count() / 1'000'000);
        }
    }
    g_applied_at_ns = Common::g_wall_clock.GetTimeNS().count();

    std::string missing_event;
    if (!system.CoreTiming().RestoreState(snapshot, &missing_event)) {
        LOG_ERROR(Core, "Save state: CoreTiming event '{}' disappeared before apply",
                  missing_event);
        return Result::LayoutMismatch;
    }

    LOG_INFO(Core, "Save state: restored CoreTiming cpu_ticks={}, {} pending events",
             snapshot.cpu_ticks, snapshot.events.size());
    return Result::Success;
}

} // namespace Core::SaveState::CoreTimingState
