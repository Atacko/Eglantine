// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include "common/logging.h"
#include "core/core.h"
#include "core/hle/service/nvdrv/core/container.h"
#include "core/hle/service/nvdrv/core/nvmap.h"
#include "core/hle/service/nvdrv/devices/nvhost_gpu.h"
#include "core/hle/service/nvdrv/devices/nx2_stub_device.h"
#include "core/hle/service/nvdrv/ioctl_journal.h"
#include "core/hle/service/nvdrv/nvdrv.h"
#include "core/hle/service/nvdrv/nvdrv_interface.h"
#include "core/hle/service/sm/sm.h"
#include "core/savestate/gpu_state.h"
#include "video_core/control/channel_state.h"
#include "video_core/gpu.h"
#include "video_core/nx2.h"
#include "video_core/savestate_channel.h"

namespace Core::SaveState::GpuState {

namespace {

using Common::SaveState::Archive;
using Registry = Service::Nvidia::Devices::Nx2GpuMemoryRegistry;
using Service::Nvidia::IoctlJournal;
using Service::Nvidia::JournalDevice;
using Service::Nvidia::Ioctl;

constexpr std::size_t MaxChannels = 64;

struct SavedChannel {
    s32 fd = 0;
    std::vector<u8> data;
};

struct Snapshot {
    u8 has_nvdrv = 0;
    std::vector<Registry::SavedMapping> mappings;
    u32 nvmap_next_id = 0;
    std::vector<IoctlJournal::Entry> journal;
    std::vector<SavedChannel> channels;
    std::vector<u8> macros;
    std::vector<Registry::SavedSparseRegion> sparse_regions;
    std::vector<Registry::SavedSparsePage> sparse_pages;
};

static_assert(std::is_trivially_copyable_v<Registry::SavedMapping>);
static_assert(std::is_trivially_copyable_v<Registry::SavedSparseRegion>);
static_assert(std::is_trivially_copyable_v<Registry::SavedSparsePage>);

Result Serialize(Archive& ar, Snapshot& s, u32 version) {
    ar.Do(s.has_nvdrv);
    ar.Do(s.mappings);
    ar.Do(s.nvmap_next_id);
    u32 count = static_cast<u32>(s.journal.size());
    ar.Do(count);
    if (ar.IsReading()) {
        if (!ar.Ok() || count > IoctlJournal::MaxEntries) {
            ar.Fail("GPUS journal entry count is out of range");
            return Result::Corrupt;
        }
        s.journal.resize(count);
    }
    for (auto& e : s.journal) {
        ar.Do(e.fd);
        ar.Do(e.command);
        ar.Do(e.kind);
        ar.Do(e.device);
        ar.Do(e.compare_output);
        ar.Do(e.reserved);
        ar.Do(e.inline_output_size);
        ar.Do(e.input);
        ar.Do(e.inline_input);
        ar.Do(e.output);
    }
    count = static_cast<u32>(s.channels.size());
    ar.Do(count);
    if (ar.IsReading()) {
        if (!ar.Ok() || count > MaxChannels) {
            ar.Fail("GPUS channel count is out of range");
            return Result::Corrupt;
        }
        s.channels.resize(count);
    }
    for (auto& channel : s.channels) {
        ar.Do(channel.fd);
        ar.Do(channel.data);
    }
    ar.Do(s.macros);
    if (version >= 2) {
        ar.Do(s.sparse_regions);
        ar.Do(s.sparse_pages);
    }
    return ar.Ok() ? Result::Success : Result::Corrupt;
}

std::shared_ptr<Service::Nvidia::Module> FindNvdrvModule(Core::System& system) {
    auto nvdrv = system.ServiceManager().GetService<Service::Nvidia::NVDRV>("nvdrv", false);
    return nvdrv ? nvdrv->GetModule() : nullptr;
}

struct ChannelRef {
    s32 fd;
    Tegra::Control::ChannelState* state;
};

std::vector<ChannelRef> OpenChannels(Service::Nvidia::Module& module) {
    std::vector<ChannelRef> out;
    module.ForEachOpenFile([&](s32 fd, Service::Nvidia::Devices::nvdevice&) {
        if (module.GetJournalDevice(fd) == JournalDevice::Gpu) {
            auto device = module.GetDevice<Service::Nvidia::Devices::nvhost_gpu>(fd);
            out.push_back({fd, &device->GetChannelStateForSaveState()});
        }
    });
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.fd < b.fd; });
    return out;
}

struct DrainResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool idle = false;
    std::string why;
    std::vector<SavedChannel> channels;
    std::vector<u8> macros;
};

void CaptureOnGpuThread(Core::System& system, const std::vector<ChannelRef>& channels,
                        DrainResult& result) {
    std::vector<SavedChannel> saved;
    std::vector<u8> macros;
    std::string why;
    bool idle = true;
    for (const auto& channel : channels) {
        if (!Tegra::SaveState::IsChannelIdle(*channel.state, why)) {
            why = fmt::format("channel fd {}: {}", channel.fd, why);
            idle = false;
            break;
        }
    }
    if (idle) {
        for (const auto& channel : channels) {
            if (!channel.state->initialized) {
                continue;
            }
            SavedChannel out{channel.fd, {}};
            std::string error;
            if (!Tegra::SaveState::CaptureChannel(system, *channel.state, out.data, error)) {
                why = fmt::format("channel fd {}: {}", channel.fd, error);
                idle = false;
                break;
            }
            if (macros.empty() &&
                !Tegra::SaveState::CaptureMacros(*channel.state, macros, error)) {
                why = fmt::format("macro RAM: {}", error);
                idle = false;
                break;
            }
            saved.push_back(std::move(out));
        }
    }
    std::scoped_lock lk{result.mutex};
    result.done = true;
    result.idle = idle;
    result.why = std::move(why);
    result.channels = std::move(saved);
    result.macros = std::move(macros);
    result.cv.notify_all();
}

bool DrainAndCapture(Core::System& system, const std::vector<ChannelRef>& channels,
                     Snapshot& snapshot, std::string& why) {
    using namespace std::chrono_literals;
    constexpr int Attempts = 20;
    for (int attempt = 0; attempt < Attempts; ++attempt) {
        auto result = std::make_shared<DrainResult>();
        system.GPU().RunInOrder([&system, channels, result] {
            CaptureOnGpuThread(system, channels, *result);
        });
        std::unique_lock lk{result->mutex};
        if (!result->cv.wait_for(lk, 2s, [&] { return result->done; })) {
            why = "the GPU thread didn't reach the save point within 2 s";
            return false;
        }
        if (result->idle) {
            snapshot.channels = std::move(result->channels);
            snapshot.macros = std::move(result->macros);
            if (attempt != 0) {
                LOG_INFO(Core, "Save state: GPUS GPU idle after {} drain attempts", attempt + 1);
            }
            return true;
        }
        why = result->why;
        lk.unlock();
        std::this_thread::sleep_for(100ms);
    }
    return false;
}

bool SameJournal(const std::vector<IoctlJournal::Entry>& a,
                 const std::vector<IoctlJournal::Entry>& b, std::string& why) {
    if (a.size() != b.size()) {
        why = fmt::format("{} journal entries saved, {} now", a.size(), b.size());
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const auto& x = a[i];
        const auto& y = b[i];
        if (x.fd != y.fd || x.command != y.command || x.kind != y.kind || x.device != y.device ||
            x.input != y.input || x.inline_input != y.inline_input ||
            (x.compare_output != 0 && x.output != y.output)) {
            why = fmt::format("journal entry {} differs (fd {} cmd {:#x} saved, fd {} cmd {:#x} now)",
                              i, x.fd, x.command, y.fd, y.command);
            return false;
        }
    }
    return true;
}

bool SameMappings(const std::vector<Registry::SavedMapping>& a,
                  const std::vector<Registry::SavedMapping>& b, std::string& why) {
    const auto key = [](const Registry::SavedMapping& m) {
        return std::tuple{m.gpu_address, m.cpu_address, m.size};
    };
    auto x = a;
    auto y = b;
    std::ranges::sort(x, {}, key);
    std::ranges::sort(y, {}, key);
    if (!std::ranges::equal(x, y, {}, key, key)) {
        why = fmt::format("{} GPU mappings saved, {} now (or different ranges)", a.size(), b.size());
        return false;
    }
    return true;
}

template <typename T, typename Key>
bool HasDuplicateKey(const std::vector<T>& items, Key key) {
    std::vector<std::invoke_result_t<Key, const T&>> keys;
    keys.reserve(items.size());
    for (const auto& item : items) {
        keys.push_back(key(item));
    }
    std::ranges::sort(keys);
    return std::ranges::adjacent_find(keys) != keys.end();
}

Result ValidateBlobs(const Snapshot& snapshot) {
    std::string error;
    if (snapshot.channels.empty() != snapshot.macros.empty()) {
        LOG_ERROR(Core, "Save state: GPUS channels and macro RAM must be saved together");
        return Result::Corrupt;
    }
    if (HasDuplicateKey(snapshot.channels, [](const SavedChannel& c) { return c.fd; })) {
        LOG_ERROR(Core, "Save state: GPUS a channel fd is saved twice");
        return Result::Corrupt;
    }
    if (HasDuplicateKey(snapshot.sparse_regions,
                        [](const Registry::SavedSparseRegion& r) { return r.gpu_address; }) ||
        HasDuplicateKey(snapshot.sparse_pages,
                        [](const Registry::SavedSparsePage& p) { return p.gpu_address; })) {
        LOG_ERROR(Core, "Save state: GPUS duplicate sparse mapping start address");
        return Result::Corrupt;
    }
    for (const auto& saved : snapshot.channels) {
        if (!Tegra::SaveState::ValidateChannel(saved.data, error)) {
            LOG_ERROR(Core, "Save state: GPUS channel fd {}: {}", saved.fd, error);
            return Result::Corrupt;
        }
    }
    if (!snapshot.macros.empty() && !Tegra::SaveState::ValidateMacros(snapshot.macros, error)) {
        LOG_ERROR(Core, "Save state: GPUS macro RAM: {}", error);
        return Result::Corrupt;
    }
    return Result::Success;
}

struct RestoreResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool cancelled = false;
    bool ok = false;
    std::string why;
};

Result LoadSameBoot(Core::System& system, const Snapshot& snapshot, const LoadContext& ctx) {
    using namespace std::chrono_literals;
    auto module = FindNvdrvModule(system);
    if ((snapshot.has_nvdrv != 0) != static_cast<bool>(module)) {
        LOG_ERROR(Core, "Save state: GPUS nvdrv presence differs from the save");
        return Result::LayoutMismatch;
    }
    auto& registry = Registry::Get();
    std::string why;
    if (registry.HasSaveStateError(why)) {
        LOG_ERROR(Core, "Save state: GPUS same-boot load refused: {}", why);
        return Result::Unsupported;
    }
    if (registry.HasSparseRegions() || !snapshot.sparse_regions.empty() ||
        !snapshot.sparse_pages.empty()) {
        LOG_ERROR(Core, "Save state: GPUS same-boot load: sparse GPU regions exist now or in the "
                        "save");
        return Result::Unsupported;
    }
    if (!SameMappings(snapshot.mappings, registry.SnapshotMappings(), why)) {
        LOG_ERROR(Core, "Save state: GPUS same-boot load refused, GPU objects changed since the "
                        "save: {}",
                  why);
        return Result::Unsupported;
    }
    if (!module) {
        return Result::Success;
    }
    std::vector<IoctlJournal::Entry> now;
    if (!module->GetIoctlJournal().Snapshot(now, why)) {
        LOG_ERROR(Core, "Save state: GPUS same-boot load refused: nvdrv state now: {}", why);
        return Result::Unsupported;
    }
    if (!SameJournal(snapshot.journal, now, why)) {
        LOG_ERROR(Core, "Save state: GPUS same-boot load refused, GPU objects changed since the "
                        "save: {}",
                  why);
        return Result::Unsupported;
    }
    const auto channels = OpenChannels(*module);
    std::vector<ChannelRef> targets;
    for (const auto& saved : snapshot.channels) {
        const auto it = std::ranges::find(channels, saved.fd, &ChannelRef::fd);
        if (it == channels.end()) {
            LOG_ERROR(Core, "Save state: GPUS same-boot load: channel fd {} is gone", saved.fd);
            return Result::LayoutMismatch;
        }
        targets.push_back(*it);
    }
    for (const auto& channel : channels) {
        if (channel.state->initialized &&
            std::ranges::find(snapshot.channels, channel.fd, &SavedChannel::fd) ==
                snapshot.channels.end()) {
            LOG_ERROR(Core,
                      "Save state: GPUS same-boot load refused, channel fd {} initialized after "
                      "the save",
                      channel.fd);
            return Result::Unsupported;
        }
    }
    if (ctx.phase == LoadPhase::Validate) {
        if (const Result valid = ValidateBlobs(snapshot); valid != Result::Success) {
            return valid;
        }
        Snapshot ignored;
        if (!DrainAndCapture(system, channels, ignored, why)) {
            LOG_ERROR(Core, "Save state: GPUS same-boot load: the GPU didn't get idle: {}", why);
            return Result::Unsupported;
        }
        return Result::Success;
    }

    auto payload = std::make_shared<std::pair<std::vector<SavedChannel>, std::vector<u8>>>(
        snapshot.channels, snapshot.macros);
    auto result = std::make_shared<RestoreResult>();
    system.GPU().RunInOrder([payload, targets, result] {
        std::scoped_lock lk{result->mutex};
        if (result->cancelled) {
            return;
        }
        const auto& [saved_channels, saved_macros] = *payload;
        std::string error;
        bool ok = true;
        bool macros_done = saved_macros.empty();
        for (size_t i = 0; i < targets.size() && ok; ++i) {
            auto& state = *targets[i].state;
            if (!Tegra::SaveState::IsChannelIdle(state, error)) {
                error = fmt::format("channel fd {} is busy again: {}", targets[i].fd, error);
                ok = false;
                break;
            }
            if (!state.initialized) {
                error = fmt::format("channel fd {} isn't initialized", targets[i].fd);
                ok = false;
                break;
            }
            ok = Tegra::SaveState::RestoreChannel(state, saved_channels[i].data, error);
            if (ok && !macros_done) {
                ok = Tegra::SaveState::RestoreMacros(state, saved_macros, error);
                macros_done = ok;
            }
            if (!ok) {
                error = fmt::format("channel fd {}: {}", targets[i].fd, error);
            }
        }
        result->done = true;
        result->ok = ok;
        result->why = std::move(error);
        result->cv.notify_all();
    });
    std::unique_lock lk{result->mutex};
    if (!result->cv.wait_for(lk, 5s, [&] { return result->done; })) {
        result->cancelled = true;
        LOG_CRITICAL(Core, "Save state: GPUS same-boot restore didn't run on the GPU thread");
        return Result::LayoutMismatch;
    }
    if (!result->ok) {
        LOG_CRITICAL(Core, "Save state: GPUS same-boot restore failed: {}", result->why);
        return Result::Corrupt;
    }
    LOG_INFO(Core,
             "Save state: GPUS same-boot load: GPU objects unchanged ({} journal entries, {} "
             "mappings), engine state of {} channels and macro RAM restored",
             snapshot.journal.size(), snapshot.mappings.size(), targets.size());
    return Result::Success;
}

}

Result DrainBeforeSave(Core::System& system) {
    auto module = FindNvdrvModule(system);
    if (!module) {
        return Result::Success;
    }
    const auto channels = OpenChannels(*module);
    if (channels.empty()) {
        return Result::Success;
    }
    Snapshot scratch{};
    std::string why;
    if (!DrainAndCapture(system, channels, scratch, why)) {
        LOG_ERROR(Core, "Save state: the GPU didn't get idle before saving memory: {}", why);
        return Result::Unsupported;
    }
    return Result::Success;
}

Result Save(Core::System& system, Archive& ar) {
    Snapshot snapshot{};
    auto module = FindNvdrvModule(system);
    auto& registry = Registry::Get();
    std::string registry_error;
    if (registry.HasSaveStateError(registry_error)) {
        LOG_ERROR(Core, "Save state: GPUS registry state can't be saved: {}", registry_error);
        return Result::Unsupported;
    }
    snapshot.mappings = registry.SnapshotMappings();
    registry.SnapshotSparse(snapshot.sparse_regions, snapshot.sparse_pages);
    if (module) {
        snapshot.has_nvdrv = 1;
        std::string error;
        if (!module->GetIoctlJournal().Snapshot(snapshot.journal, error)) {
            LOG_ERROR(Core, "Save state: GPUS nvdrv state can't be saved: {}", error);
            return Result::Unsupported;
        }
        const bool orphaned_nvmap = std::ranges::any_of(snapshot.journal, [](const auto& e) {
            return e.fd < 0 && e.device == static_cast<u8>(JournalDevice::Nvmap);
        });
        if (orphaned_nvmap && !module->HasOpenJournalDevice(JournalDevice::Nvmap)) {
            LOG_ERROR(Core, "Save state: GPUS nvmap objects outlive every nvmap fd, so they can't be "
                            "rebuilt on load");
            return Result::Unsupported;
        }
        snapshot.nvmap_next_id = module->GetContainer().GetNvMapFile().GetNextHandleIdForSaveState();
        const auto channels = OpenChannels(*module);
        if (!channels.empty() && !Tegra::g_nx2_ampere) {
            LOG_ERROR(Core, "Save state: GPUS engine state is only saved for Switch 2 GPU "
                            "channels (Switch 1 macros are not)");
            return Result::Unsupported;
        }
        std::string why;
        if (!DrainAndCapture(system, channels, snapshot, why)) {
            LOG_ERROR(Core, "Save state: GPUS the GPU didn't get idle, not saving work in flight: "
                            "{}",
                      why);
            return Result::Unsupported;
        }
        if (snapshot.channels.size() > MaxChannels) {
            LOG_ERROR(Core, "Save state: GPUS {} channels exceeds limit {}",
                      snapshot.channels.size(), MaxChannels);
            return Result::Unsupported;
        }
    }
    const Result result = Serialize(ar, snapshot, Version);
    if (result == Result::Success) {
        size_t journal_bytes = 0;
        for (const auto& e : snapshot.journal) {
            journal_bytes += e.input.size() + e.inline_input.size() + e.output.size();
        }
        size_t channel_bytes = 0;
        for (const auto& c : snapshot.channels) {
            channel_bytes += c.data.size();
        }
        LOG_INFO(Core,
                 "Save state: GPUS {} GPU mappings, {} sparse regions ({} blocks/tiles), {} journal "
                 "entries ({} bytes), {} channels ({} bytes), macro RAM {} bytes",
                 snapshot.mappings.size(), snapshot.sparse_regions.size(),
                 snapshot.sparse_pages.size(), snapshot.journal.size(), journal_bytes,
                 snapshot.channels.size(), channel_bytes, snapshot.macros.size());
    }
    return result;
}

Result Load(Core::System& system, Archive& ar, u32 version, const LoadContext& ctx) {
    Snapshot snapshot{};
    if (const Result result = Serialize(ar, snapshot, version); result != Result::Success) {
        return result;
    }
    if (!ctx.fresh_boot) {
        return LoadSameBoot(system, snapshot, ctx);
    }
    auto module = FindNvdrvModule(system);
    auto& registry = Registry::Get();
    if (snapshot.has_nvdrv != 0 && !module) {
        LOG_ERROR(Core, "Save state: GPUS the save has nvdrv state, this boot has no nvdrv");
        return Result::LayoutMismatch;
    }
    for (const auto& e : snapshot.journal) {
        if (e.kind < 1 || e.kind > 3 || e.device > static_cast<u8>(JournalDevice::Stub) ||
            (e.kind != 3 && e.inline_output_size != 0) ||
            e.inline_output_size > IoctlJournal::MaxInlineOutputSize) {
            LOG_ERROR(Core, "Save state: GPUS journal entry for fd {} is damaged", e.fd);
            return Result::Corrupt;
        }
        Ioctl command{};
        command.raw = e.command;
        if (!IoctlJournal::IsRecordable(static_cast<JournalDevice>(e.device), command, e.kind)) {
            LOG_ERROR(Core, "Save state: GPUS journal entry for fd {} has ioctl {:08X}, which the journal "
                      "doesn't record", e.fd, e.command);
            return Result::Unsupported;
        }
    }
    if (ctx.phase == LoadPhase::Validate) {
        if (!registry.IsPristine()) {
            LOG_ERROR(Core, "Save state: GPUS this boot already has GPU mappings");
            return Result::LayoutMismatch;
        }
        if (module && !module->GetIoctlJournal().Empty()) {
            LOG_ERROR(Core, "Save state: GPUS this boot already ran state-building nvdrv ioctls");
            return Result::LayoutMismatch;
        }
        if (const Result valid = ValidateBlobs(snapshot); valid != Result::Success) {
            return valid;
        }
        if (!snapshot.macros.empty() && snapshot.channels.empty()) {
            LOG_ERROR(Core,
                      "Save state: GPUS macro RAM saved without a channel to restore it into");
            return Result::Corrupt;
        }
        return Result::Success;
    }

    if (!registry.RestoreMappings(snapshot.mappings, snapshot.sparse_regions,
                                  snapshot.sparse_pages)) {
        LOG_ERROR(Core, "Save state: GPUS GPU mappings exist already");
        return Result::LayoutMismatch;
    }
    if (!module) {
        return Result::Success;
    }
    std::string error;
    if (!module->ReplayIoctlJournal(snapshot.journal, error)) {
        LOG_ERROR(Core, "Save state: GPUS nvdrv journal replay failed: {}", error);
        return Result::LayoutMismatch;
    }
    auto& nvmap = module->GetContainer().GetNvMapFile();
    nvmap.SetNextHandleIdForSaveState(
        std::max(nvmap.GetNextHandleIdForSaveState(), snapshot.nvmap_next_id));

    bool macros_restored = snapshot.macros.empty();
    for (const auto& saved : snapshot.channels) {
        if (module->GetJournalDevice(saved.fd) != JournalDevice::Gpu) {
            LOG_ERROR(Core, "Save state: GPUS channel fd {} is not a GPU channel on this boot",
                      saved.fd);
            return Result::LayoutMismatch;
        }
        auto device = module->GetDevice<Service::Nvidia::Devices::nvhost_gpu>(saved.fd);
        if (!device->InitChannelForSaveState()) {
            LOG_ERROR(Core, "Save state: GPUS channel fd {} has no address space after the replay",
                      saved.fd);
            return Result::LayoutMismatch;
        }
        auto& channel = device->GetChannelStateForSaveState();
        if (!Tegra::SaveState::RestoreChannel(channel, saved.data, error)) {
            LOG_ERROR(Core, "Save state: GPUS channel fd {}: {}", saved.fd, error);
            return Result::Corrupt;
        }
        if (!macros_restored) {
            if (!Tegra::SaveState::RestoreMacros(channel, snapshot.macros, error)) {
                LOG_ERROR(Core, "Save state: GPUS macro RAM: {}", error);
                return Result::Corrupt;
            }
            macros_restored = true;
        }
    }
    if (!macros_restored) {
        LOG_ERROR(Core, "Save state: GPUS macro RAM saved without a channel to restore it into");
        return Result::Corrupt;
    }
    LOG_INFO(Core,
             "Save state: GPUS restored {} GPU mappings, {} sparse regions ({} blocks/tiles), "
             "replayed {} nvdrv ioctls, {} channels",
             snapshot.mappings.size(), snapshot.sparse_regions.size(), snapshot.sparse_pages.size(),
             snapshot.journal.size(), snapshot.channels.size());
    return Result::Success;
}

}
