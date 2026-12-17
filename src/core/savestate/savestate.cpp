// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <system_error>
#include <thread>

#include "common/cpu_features.h"
#include "common/fs/file.h"
#include "common/logging.h"
#include "common/scm_rev.h"
#include "common/scope_exit.h"
#include "core/core.h"
#include "core/core_timing.h"
#include "core/hle/kernel/k_process.h"
#include "core/hle/nvn/bridge.h"
#include "core/savestate/core_timing_state.h"
#include "core/savestate/cpu_state.h"
#include "core/savestate/driver_globals.h"
#include "core/savestate/enabled.h"
#include "core/savestate/gpu_state.h"
#include "core/savestate/kernel_state.h"
#include "core/savestate/page_table_state.h"
#include "core/savestate/process_memory.h"
#include "core/savestate/savestate.h"
#include "core/savestate/service_inventory.h"
#include "core/savestate/service_state.h"

namespace Core::SaveState {

namespace {

using Common::SaveState::Archive;

// Load runs Validate on every section, then Apply in this order: the memory map is rebuilt and
// driver modes (DRVG) are set before SVCI replays creation commands (which read them) and
// maps HLE-owned Shared memory blocks, memory is written after Shared blocks are mapped,
// per-service state (SVST) after the sessions exist and memory holds the guest's syncpt page,
// GPU state (GPUS) after that: mappings, nvdrv ioctl journal replay, channel engine state,
// timing before thread contexts (with SVCI having created service-owned timing events), and CPU
// contexts before kernel state patches pc/x0-x7 for re-executed wait SVCs.
constexpr std::array BuiltinSubsystems{
    Subsystem{PageTableState::Tag, "page table", 1, PageTableState::Version,
              &PageTableState::Save, &PageTableState::Load},
    Subsystem{DriverGlobals::Tag, "driver globals", 1, DriverGlobals::Version,
              &DriverGlobals::Save, &DriverGlobals::Load},
    Subsystem{ServiceInventory::Tag, "service inventory", 1, ServiceInventory::Version,
              &ServiceInventory::Save, &ServiceInventory::Load, true},
    Subsystem{ProcessMemory::Tag, "process memory", 1, ProcessMemory::Version,
              &ProcessMemory::Save, &ProcessMemory::Load},
    Subsystem{ServiceState::Tag, "service state", 2, ServiceState::Version,
              &ServiceState::Save, &ServiceState::Load},
    Subsystem{GpuState::Tag, "gpu state", 1, GpuState::Version, &GpuState::Save,
              &GpuState::Load},
    Subsystem{CoreTimingState::Tag, "core timing", 1, CoreTimingState::Version,
              &CoreTimingState::Save, &CoreTimingState::Load},
    Subsystem{CpuState::Tag, "cpu state", 1, CpuState::Version, &CpuState::Save,
              &CpuState::Load},
    Subsystem{KernelState::Tag, "kernel state", 1, KernelState::Version, &KernelState::Save,
              &KernelState::Load},
};

const Subsystem* FindSubsystem(u32 tag) {
    for (const auto& subsystem : BuiltinSubsystems) {
        if (subsystem.tag == tag) {
            return &subsystem;
        }
    }
    return nullptr;
}

// Save states are off (Settings::values.save_states, latched at boot): the bookkeeping a save
// needs never ran, so neither a save nor a load can work.
[[nodiscard]] bool RefuseWhenDisabled() {
    if (Enabled()) {
        return false;
    }
    LOG_ERROR(Core, "Save states are disabled: enable Settings > System > Core (Enable save states "
                    "(experimental)) and restart the game");
    return true;
}

Result CheckReady(Core::System& system, bool require_paused) {
    if (!system.IsPoweredOn()) {
        return Result::NotPoweredOn;
    }
    // System::Pause parks every guest thread (KernelCore::SuspendEmulation) and stops CoreTiming.
    if (require_paused && !system.IsPaused()) {
        return Result::NotPaused;
    }
    if (system.ApplicationProcess() == nullptr) {
        return Result::NoApplication;
    }
    // VTX-HLE keeps its NVN state in host tables (bridge, runtime, recorder, Vulkan context) that
    // no section saves yet (notes/nvn-savestate-survey-agy.md): a "successful" state would hang.
    const auto& bridge = Core::NvnHle::Bridge::Instance();
    if (bridge.IsActive() && bridge.IsHleActive()) {
        LOG_ERROR(Core, "Save state: not supported with the VTX-HLE (NVN) graphics path yet; "
                        "switch the graphics path to Emulated GPU");
        return Result::Unsupported;
    }
    return Result::Success;
}

Result RunLoadPass(Core::System& system, std::span<const u8> body, const LoadContext& ctx) {
    Archive ar = Archive::ForRead(body);
    std::array<bool, BuiltinSubsystems.size()> seen{};
    size_t min_index = 0;
    while (const auto tag = ar.PeekSectionTag()) {
        const Subsystem* subsystem = FindSubsystem(*tag);
        if (subsystem == nullptr) {
            LOG_ERROR(Core, "Save state: unknown section {}",
                      Common::SaveState::TagToString(*tag));
            return Result::UnknownSection;
        }
        const size_t index = static_cast<size_t>(subsystem - BuiltinSubsystems.data());
        if (index < min_index) {
            LOG_ERROR(Core, "Save state: section {} is out of order or duplicated",
                      subsystem->name);
            return Result::Corrupt;
        }
        min_index = index + 1;
        Common::SaveState::SectionScope section{ar, subsystem->tag, subsystem->min_version,
                                                subsystem->version};
        if (!section) {
            LOG_ERROR(Core, "Save state: {}", ar.Error());
            return Result::Corrupt;
        }
        const Result result = subsystem->load(system, ar, section.Version(), ctx);
        if (result != Result::Success) {
            LOG_ERROR(Core, "Save state: loading {} failed: {} {}", subsystem->name,
                      ResultToString(result), ar.Error());
            return result;
        }
        seen[index] = true;
    }
    if (!ar.Ok() || ar.Remaining() != 0) {
        LOG_ERROR(Core, "Save state: trailing or unreadable data: {}", ar.Error());
        return Result::Corrupt;
    }
    for (size_t i = 0; i < seen.size(); ++i) {
        if (!seen[i] && !BuiltinSubsystems[i].optional_on_load) {
            LOG_ERROR(Core, "Save state: missing section {}", BuiltinSubsystems[i].name);
            return Result::MissingSection;
        }
    }
    return Result::Success;
}

Result ValidateHeader(Core::System& system, const Common::SaveState::FileHeader& header,
                      bool any_build) {
    const auto check = Common::SaveState::CheckFileHeader(
        header, any_build ? std::string_view{} : std::string_view{Common::g_scm_rev});
    if (any_build && check == Common::SaveState::FileCheck::Ok &&
        Common::SaveState::ViewString(header.build_revision) != Common::g_scm_rev) {
        LOG_WARNING(
            Core, "Save state: written by build {}, loading anyway (EDEN_NX2_SAVESTATE_ANY_BUILD)",
            Common::SaveState::ViewString(header.build_revision));
    }
    if (check != Common::SaveState::FileCheck::Ok) {
        LOG_ERROR(Core, "Save state: {} (written by {})",
                  Common::SaveState::FileCheckToString(check),
                  Common::SaveState::ViewString(header.build_revision));
        return check == Common::SaveState::FileCheck::BuildMismatch ? Result::BuildMismatch
                                                                    : Result::BadFile;
    }
    if (header.program_id != system.ApplicationProcess()->GetProgramId()) {
        return Result::ProgramMismatch;
    }
    return Result::Success;
}

Result LoadFromBufferImpl(Core::System& system, std::span<const u8> file, bool fresh_boot) {
    if (const Result ready = CheckReady(system, !fresh_boot); ready != Result::Success) {
        return ready;
    }

    if (file.size() < sizeof(Common::SaveState::FileHeader)) {
        LOG_ERROR(Core, "Save state: {}",
                  Common::SaveState::FileCheckToString(Common::SaveState::FileCheck::TooShort));
        return Result::BadFile;
    }
    Common::SaveState::FileHeader header{};
    std::memcpy(&header, file.data(), sizeof(header));
    const bool any_build = AllowAnyBuild();
    if (const Result header_result = ValidateHeader(system, header, any_build);
        header_result != Result::Success) {
        return header_result;
    }

    std::vector<u8> body_storage;
    std::span<const u8> body;
    const auto check = Common::SaveState::UnpackFileView(
        file, any_build ? std::string_view{} : std::string_view{Common::g_scm_rev}, header,
        body_storage, body);
    if (check != Common::SaveState::FileCheck::Ok) {
        LOG_ERROR(Core, "Save state: {} (written by {})",
                  Common::SaveState::FileCheckToString(check),
                  Common::SaveState::ViewString(header.build_revision));
        return check == Common::SaveState::FileCheck::BuildMismatch ? Result::BuildMismatch
                                                                    : Result::BadFile;
    }

    SCOPE_EXIT {
        PageTableState::ClearPendingSharedBlocks();
        ServiceInventory::ClearValidated();
        ServiceState::ClearValidated();
        CpuState::ClearSavedThreadContexts();
    };

    // Same boot: GPU work still queued would advance syncpoints (and memory) after SVST and
    // PMEM put them back. Refused before anything changes if the GPU doesn't get idle.
    if (!fresh_boot) {
        if (const Result drained = GpuState::DrainBeforeSave(system); drained != Result::Success) {
            return drained;
        }
    }
    if (const Result result = RunLoadPass(system, body, LoadContext{LoadPhase::Validate, fresh_boot});
        result != Result::Success) {
        return result;
    }
    if (const Result result = RunLoadPass(system, body, LoadContext{LoadPhase::Apply, fresh_boot});
        result != Result::Success) {
        LOG_CRITICAL(Core, "Save state apply failed after validation: {}", ResultToString(result));
        return Result::ApplyFailed;
    }
    // The sections after CTIM (CPU, kernel) ran on the clock that CTIM put at the saved time.
    if (const s64 applied = CoreTimingState::TakeClockAppliedAtNs();
        applied != 0 && system.CoreTiming().IsMulticore()) {
        const std::chrono::nanoseconds spent{Common::g_wall_clock.GetTimeNS().count() - applied};
        if (spent.count() > 0 && Common::g_wall_clock.RewindForSaveState(spent)) {
            LOG_INFO(Core, "Save state: guest clock held for the {} ms the load took after "
                           "CoreTiming", spent.count() / 1'000'000);
        }
    }
    return Result::Success;
}

Result ReadFileBytes(Core::System& system, const std::filesystem::path& path, bool fresh_boot,
                     std::vector<u8>& out_file) {
    Common::FS::IOFile in{path, Common::FS::FileAccessMode::Read,
                          Common::FS::FileType::BinaryFile};
    if (!in.IsOpen()) {
        return Result::IoError;
    }
    if (const Result ready = CheckReady(system, !fresh_boot); ready != Result::Success) {
        return ready;
    }
    const u64 file_size = in.GetSize();
    if (file_size < sizeof(Common::SaveState::FileHeader)) {
        return Result::BadFile;
    }
    Common::SaveState::FileHeader header{};
    if (!in.ReadObject(header)) {
        return Result::IoError;
    }
    if (const Result header_result = ValidateHeader(system, header, AllowAnyBuild());
        header_result != Result::Success) {
        return header_result;
    }
    const u64 payload_size = file_size - sizeof(header);
    const bool compressed =
        (header.flags & Common::SaveState::FileHeader::FlagBodyCompressed) != 0;
    if (payload_size > Common::SaveState::MaxBodySize ||
        file_size > std::numeric_limits<size_t>::max() ||
        (!compressed && payload_size != header.body_size) ||
        (compressed && header.body_size > Common::SaveState::MaxBodySize)) {
        return Result::BadFile;
    }
    out_file.resize(static_cast<size_t>(file_size));
    std::memcpy(out_file.data(), &header, sizeof(header));
    const std::span<u8> payload{out_file.data() + sizeof(header),
                                static_cast<size_t>(payload_size)};
    if (in.ReadSpan(payload) != payload.size()) {
        return Result::IoError;
    }
    return Result::Success;
}

} // namespace

bool AllowAnyBuild() {
    // EDEN_NX2_SAVESTATE_ANY_BUILD=1 (testing, e.g. one gameplay state for an A/B of two builds):
    // skip the build revision check. Section versions and the layout checks still apply, but a
    // build whose saved structures changed without a version bump can misload.
    static const bool any_build = [] {
        const char* value = std::getenv("EDEN_NX2_SAVESTATE_ANY_BUILD");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    return any_build;
}

std::string_view ResultToString(Result result) {
    switch (result) {
    case Result::Success:
        return "success";
    case Result::NotPoweredOn:
        return "no game is running";
    case Result::NotPaused:
        return "emulation must be paused";
    case Result::NoApplication:
        return "no application process";
    case Result::IoError:
        return "file could not be read or written";
    case Result::BadFile:
        return "not a valid save state";
    case Result::BuildMismatch:
        return "save state was written by a different build";
    case Result::ProgramMismatch:
        return "save state belongs to a different game";
    case Result::UnknownSection:
        return "save state has a section this build does not know";
    case Result::MissingSection:
        return "save state lacks a required section";
    case Result::LayoutMismatch:
        return "the game's memory layout differs from the save state";
    case Result::Unsupported:
        return "save state contains unsupported objects or state";
    case Result::Corrupt:
        return "save state is corrupt";
    case Result::ApplyFailed:
        return "save state failed while applying; emulation state is partly restored";
    }
    return "unknown";
}

std::span<const Subsystem> Subsystems() {
    return BuiltinSubsystems;
}

namespace {
std::atomic<s64> save_start_wall_ns{0};
} // namespace

s64 SaveStartWallTimeNs() {
    return save_start_wall_ns.load(std::memory_order_relaxed);
}

/// A thread caught between a condition-variable signal and its mutex hand-off can't be saved
/// (its wait can't be re-issued). The hand-off takes microseconds: let the game run a moment and
/// look again.
static Result WaitForSaveableThreads(Core::System& system) {
    constexpr int MaxTries = 200;
    for (int attempt = 0; attempt < MaxTries; ++attempt) {
        const u64 tid = KernelState::FindThreadInMutexHandoff(system);
        if (tid == 0) {
            if (attempt > 0) {
                LOG_INFO(Core, "Save state: no mutex hand-off in progress after {} short runs",
                         attempt);
            }
            return Result::Success;
        }
        if (attempt == 0) {
            LOG_INFO(Core,
                     "Save state: thread {:#x} is being handed a mutex; letting the game run "
                     "briefly before saving",
                     tid);
        }
        void(system.Run());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        void(system.Pause());
    }
    LOG_ERROR(Core, "Save state: a thread stayed in a mutex hand-off for {} tries", MaxTries);
    return Result::Unsupported;
}

static Result SaveBody(Core::System& system, Common::SaveState::FileHeader& out_header,
                       std::vector<u8>& out_body) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    if (const Result ready = CheckReady(system, true); ready != Result::Success) {
        return ready;
    }
    if (const Result handoff = WaitForSaveableThreads(system); handoff != Result::Success) {
        return handoff;
    }
    if (const Result drained = GpuState::DrainBeforeSave(system); drained != Result::Success) {
        return drained;
    }
    save_start_wall_ns.store(Common::g_wall_clock.GetTimeNS().count(), std::memory_order_relaxed);

    Archive ar = Archive::ForWrite();
    for (const auto& subsystem : BuiltinSubsystems) {
        ar.BeginSection(subsystem.tag, subsystem.min_version, subsystem.version);
        const Result result = subsystem.save(system, ar);
        ar.EndSection();
        if (result != Result::Success || !ar.Ok()) {
            LOG_ERROR(Core, "Save state: saving {} failed: {} {}", subsystem.name,
                      ResultToString(result), ar.Error());
            return result != Result::Success ? result : Result::Corrupt;
        }
    }
    out_body = ar.TakeBuffer();
    if (!ar.Ok()) {
        return Result::Corrupt;
    }

    Common::SaveState::FileHeader& header = out_header;
    header = {};
    header.program_id = system.ApplicationProcess()->GetProgramId();
    header.code_aslr_offset = system.ApplicationProcess()->GetCodeAslrOffset();
    header.flags |= Common::SaveState::FileHeader::FlagHasCodeAslrOffset;
    header.created_unix_seconds = static_cast<u64>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    Common::SaveState::CopyString(header.build_revision, Common::g_scm_rev);
    Common::SaveState::CopyString(header.build_version, Common::g_build_version);
    header.body_size = out_body.size();
    return Result::Success;
}

Result SaveToBuffer(Core::System& system, std::vector<u8>& out_file) {
    Common::SaveState::FileHeader header{};
    std::vector<u8> body;
    if (const Result result = SaveBody(system, header, body); result != Result::Success) {
        return result;
    }
    // Bulk sections compress their own data; compressing the body again costs time for little.
    out_file = Common::SaveState::PackFile(header, body, false);
    return Result::Success;
}

Result LoadFromBuffer(Core::System& system, std::span<const u8> file) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    return LoadFromBufferImpl(system, file, false);
}

Result LoadIntoFreshProcessBuffer(Core::System& system, std::span<const u8> file) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    return LoadFromBufferImpl(system, file, true);
}

Result SaveToFile(Core::System& system, const std::filesystem::path& path) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    // The guest is paused for the whole save, but the multicore guest clock follows the host
    // clock: without this the game sees the save's duration (often 20+ s) pass in one step.
    if (CheckReady(system, true) == Result::Success) {
        if (const Result handoff = WaitForSaveableThreads(system); handoff != Result::Success) {
            return handoff;
        }
    }
    const auto start = Common::g_wall_clock.GetTimeNS();
    SCOPE_EXIT {
        if (!system.CoreTiming().IsMulticore()) {
            return;
        }
        const auto spent = Common::g_wall_clock.GetTimeNS() - start;
        if (Common::g_wall_clock.RewindForSaveState(spent)) {
            LOG_INFO(Core, "Save state: guest clock held for the {} ms the save took",
                     std::chrono::duration_cast<std::chrono::milliseconds>(spent).count());
        } else {
            LOG_WARNING(Core, "Save state: the guest clock can't be held; the game sees {} ms pass",
                        std::chrono::duration_cast<std::chrono::milliseconds>(spent).count());
        }
    };
    // Header and body are written separately: packing them into one buffer would need a second
    // copy of the 1-2 GB body.
    Common::SaveState::FileHeader header{};
    std::vector<u8> body;
    if (const Result result = SaveBody(system, header, body); result != Result::Success) {
        return result;
    }
    std::filesystem::path temp_path = path;
    temp_path += ".tmp";
    bool committed = false;
    SCOPE_EXIT {
        if (!committed) {
            std::error_code remove_ec;
            std::filesystem::remove(temp_path, remove_ec);
        }
    };
    {
        Common::FS::IOFile out{temp_path, Common::FS::FileAccessMode::Write,
                               Common::FS::FileType::BinaryFile};
        if (!out.IsOpen() || !out.WriteObject(header) ||
            out.WriteSpan(std::span<const u8>{body}) != body.size() || !out.Flush() ||
            !out.Close()) {
            return Result::IoError;
        }
    }
    std::error_code rename_ec;
    std::filesystem::rename(temp_path, path, rename_ec);
    if (rename_ec) {
        LOG_ERROR(Core, "Save state: failed to replace {}: {}", path.string(),
                  rename_ec.message());
        return Result::IoError;
    }
    committed = true;
    LOG_INFO(Core, "Save state written: {} ({} MiB)", path.string(),
             (sizeof(header) + body.size()) >> 20);
    return Result::Success;
}

Result LoadFromFile(Core::System& system, const std::filesystem::path& path) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    std::vector<u8> file;
    if (const Result result = ReadFileBytes(system, path, false, file); result != Result::Success) {
        return result;
    }
    return LoadFromBuffer(system, file);
}

Result LoadIntoFreshProcess(Core::System& system, const std::filesystem::path& path) {
    if (RefuseWhenDisabled()) {
        return Result::Unsupported;
    }
    std::vector<u8> file;
    if (const Result result = ReadFileBytes(system, path, true, file); result != Result::Success) {
        return result;
    }
    return LoadIntoFreshProcessBuffer(system, file);
}

void PrepareFreshBootLoad(Core::System& system, const std::filesystem::path& path) {
    system.SetFreshBootCodeAslrOffset(std::nullopt);
    Common::FS::IOFile in{path, Common::FS::FileAccessMode::Read,
                          Common::FS::FileType::BinaryFile};
    Common::SaveState::FileHeader header{};
    if (!in.IsOpen() || !in.ReadObject(header)) {
        return;
    }
    const auto check = Common::SaveState::CheckFileHeader(
        header, AllowAnyBuild() ? std::string_view{} : std::string_view{Common::g_scm_rev});
    if (check != Common::SaveState::FileCheck::Ok ||
        (header.flags & Common::SaveState::FileHeader::FlagHasCodeAslrOffset) == 0) {
        return;
    }
    system.SetFreshBootCodeAslrOffset(header.code_aslr_offset, header.program_id);
}

} // namespace Core::SaveState
