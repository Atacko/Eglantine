// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <limits>
#include <string>
#include <utility>

#include "common/cpu_features.h"
#include "common/logging.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/savestate/core_timing_state.h"
#include "core/savestate/savestate.h"
#include "core/savestate/service_inventory.h"
#include "core/savestate/service_state.h"
#include "core/savestate/service_state_blobs.h"

namespace Core::SaveState::CoreTimingState {

namespace {

using Common::SaveState::Archive;

constexpr size_t MinSerializedEventBytes =
    sizeof(u64) + sizeof(u32) + sizeof(s64) + sizeof(u64) + sizeof(s64);

Result SerializeSnapshot(Archive& ar, Core::Timing::TimingStateSnapshot& snapshot, u32 version,
                         s64& wall_time_ns) {
    if (version >= 2) {
        ar.Do(wall_time_ns);
    }
    ar.Do(snapshot.cpu_ticks);
    ar.Do(snapshot.downcount);
    ar.Do(snapshot.global_timer);
    ar.Do(snapshot.event_fifo_id);
    ar.Do(snapshot.pause_end_time);

    if (ar.IsReading() && ar.Ok()) {
        if (version >= 2 && wall_time_ns < 0) {
            ar.Fail("CoreTiming has negative wall time");
            return Result::Corrupt;
        }
        if (snapshot.global_timer < 0 || snapshot.pause_end_time < 0) {
            ar.Fail("CoreTiming has negative timer state");
            return Result::Corrupt;
        }
        if (snapshot.cpu_ticks >
            (std::numeric_limits<u64>::max)() / Common::WallClock::CPUTickToNsRatio::num) {
            ar.Fail("CoreTiming cpu_ticks overflows nanoseconds");
            return Result::Corrupt;
        }
    }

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
        if (ar.IsReading() && ar.Ok()) {
            if (evt.reschedule_time < 0) {
                ar.Fail("CoreTiming event has negative reschedule time");
                return Result::Corrupt;
            }
            if (evt.time < 0) {
                ar.Fail("CoreTiming event has negative timestamp");
                return Result::Corrupt;
            }
            if (evt.time > (std::numeric_limits<s64>::max)() - evt.reschedule_time ||
                snapshot.pause_end_time > (std::numeric_limits<s64>::max)() - evt.reschedule_time) {
                ar.Fail("CoreTiming event reschedule overflows timestamp");
                return Result::Corrupt;
            }
        }
    }

    return ar.Ok() ? Result::Success : Result::Corrupt;
}

}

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
}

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
    const bool host_timed = system.CoreTiming().IsMulticore();
    if (host_timed) {
        if (snapshot.cpu_ticks != 0 || snapshot.downcount != 0) {
            LOG_ERROR(Core, "Save state: CoreTiming state was saved in single-core mode, cannot "
                            "load in multicore mode");
            return Result::Unsupported;
        }
    } else {
        const u64 max_singlecore_ns = Common::WallClock::CPUTickToNS(snapshot.cpu_ticks);
        if (static_cast<u64>(snapshot.global_timer) > max_singlecore_ns ||
            static_cast<u64>(snapshot.pause_end_time) > max_singlecore_ns) {
            LOG_ERROR(Core, "Save state: CoreTiming state was saved in multicore mode, cannot "
                            "load in single-core mode");
            return Result::Unsupported;
        }
    }
    const s64 now_ns = Common::g_wall_clock.GetTimeNS().count();
    if (host_timed) {
        if (now_ns < 0) {
            LOG_ERROR(Core, "Save state: CoreTiming host clock is negative");
            return Result::Unsupported;
        }
        if (ctx.fresh_boot && version < 2) {
            LOG_ERROR(Core, "Save state: CoreTiming v1 has no saved host time for a fresh boot");
            return Result::Unsupported;
        }
#if defined(ARCHITECTURE_x86_64)
        const bool can_advance_clock = Common::g_wall_clock.IsNative();
#else
        constexpr bool can_advance_clock = false;
#endif
        if (wall_time_ns > now_ns && !can_advance_clock) {
            LOG_ERROR(Core, "Save state: CoreTiming the host clock can't be moved forward to the "
                            "saved time on this machine");
            return Result::Unsupported;
        }
    }

    constexpr std::string_view release_name = ServiceBlobs::Nx2Vi2State::ReleaseEventName;
    u64 releases = 0;
    for (const auto& evt : snapshot.events) {
        if (evt.name == release_name) {
            if (evt.reschedule_time != 0) {
                LOG_ERROR(Core, "Save state: CoreTiming event '{}' must not repeat", evt.name);
                return Result::Corrupt;
            }
            ++releases;
        }
    }
    if (const auto expected = ServiceState::ExpectedTimingEvents(release_name);
        expected && *expected > releases) {
        LOG_ERROR(Core,
                  "Save state: CoreTiming has {} pending '{}' events, the saved release fences "
                  "need {}",
                  releases, release_name, *expected);
        return Result::Corrupt;
    }

    for (const auto& evt : snapshot.events) {
        if (!Core::Timing::CoreTiming::FindEventType(evt.name, evt.instance_index)) {
            if (ctx.phase == LoadPhase::Validate && ctx.fresh_boot) {
                const u64 live = Core::Timing::CoreTiming::CountEventTypes(evt.name);
                const u64 creatable =
                    static_cast<u64>(ServiceInventory::MayCreateTimingEventCount(evt.name)) +
                    static_cast<u64>(ServiceState::MayCreateTimingEventCount(evt.name));
                if (creatable > 0 && evt.instance_index >= live &&
                    evt.instance_index - live < creatable) {
                    continue;
                }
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

}
