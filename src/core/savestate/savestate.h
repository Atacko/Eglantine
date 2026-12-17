// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

#include "common/common_types.h"
#include "common/savestate/archive.h"

namespace Core {
class System;
}

// Experimental save states (branch exp/save-states). Design and stage plan:
// notes/save-states-research.md. Stage P1 saves only the application process's guest memory,
// so a loaded state is useful for round-trip tests, not for continuing a game yet.
namespace Core::SaveState {

enum class Result : u32 {
    Success,
    NotPoweredOn,
    NotPaused,
    NoApplication,
    IoError,
    BadFile,
    BuildMismatch,
    ProgramMismatch,
    UnknownSection,
    MissingSection,
    LayoutMismatch,
    Unsupported,
    Corrupt,
    /// Validate passed but a section failed while applying; the system is partly restored.
    ApplyFailed,
};

[[nodiscard]] std::string_view ResultToString(Result result);

/// Whether EDEN_NX2_SAVESTATE_ANY_BUILD allows loading states from a different build revision.
[[nodiscard]] bool AllowAnyBuild();

/// Load runs every section twice: Validate reads and checks without touching the system, Apply
/// writes. Nothing is changed unless every section validates.
enum class LoadPhase : u8 { Validate, Apply };

struct LoadContext {
    LoadPhase phase = LoadPhase::Validate;
    bool fresh_boot = false;
};

/// One serializable part of the emulated system. Sections are written in registry order.
struct Subsystem {
    u32 tag;
    std::string_view name;
    u32 min_version;
    u32 version;
    /// Writes the section payload (the section header is handled by the caller).
    Result (*save)(Core::System& system, Common::SaveState::Archive& ar);
    /// Reads the payload written by `save` at `version`.
    Result (*load)(Core::System& system, Common::SaveState::Archive& ar, u32 version,
                   const LoadContext& ctx);
    bool optional_on_load = false;
};

/// The built-in subsystems in save order.
[[nodiscard]] std::span<const Subsystem> Subsystems();

/// Requires a powered-on, paused system with an application process.
[[nodiscard]] Result SaveToBuffer(Core::System& system, std::vector<u8>& out_file);

/// Host wall time (ns) when the save being written started, i.e. right after emulation paused.
/// CTIM saves this, not the time it runs (memory is dumped first, ~10 s on Hyrule), so a load
/// continues the guest clock from the pause.
[[nodiscard]] s64 SaveStartWallTimeNs();
[[nodiscard]] Result LoadFromBuffer(Core::System& system, std::span<const u8> file);
/// Fresh-boot load: applies into a newly created application process before its main thread runs.
[[nodiscard]] Result LoadIntoFreshProcessBuffer(Core::System& system, std::span<const u8> file);

[[nodiscard]] Result SaveToFile(Core::System& system, const std::filesystem::path& path);
[[nodiscard]] Result LoadFromFile(Core::System& system, const std::filesystem::path& path);
[[nodiscard]] Result LoadIntoFreshProcess(Core::System& system,
                                          const std::filesystem::path& path);

/// Call before System::Load when registering a fresh-boot load of `path`: reads the state's header
/// and has the loader put the code at the saved ASLR offset, so the memory layout matches. Does
/// nothing for an unreadable file or one without the offset (the load then reports the mismatch).
void PrepareFreshBootLoad(Core::System& system, const std::filesystem::path& path);

} // namespace Core::SaveState
