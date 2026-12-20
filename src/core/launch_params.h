// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

// SPDX-FileCopyrightText: Copyright 2026 Eden Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <string>
#include <optional>
#include "common/common_types.h"
#include "network/room.h"

namespace Core {

class System;
struct LaunchParams {
    std::string argv0{};
    std::string filepath{};
    std::string nickname{};
    std::string password{};
    std::string address{};
    std::string input_profile{};
    std::string program_args{};
    std::optional<std::string> config_path{};
    std::optional<int> selected_user{};
    bool enable_gdbstub = false;
    std::optional<u16> override_gdb_port{};
    std::optional<std::string> log_filter{};
    bool mcp_enable = false;
    std::optional<u16> mcp_port{};
    bool mcp_allow_writes = false;
    std::optional<std::string> pack_nup_source{};
    std::optional<std::string> unpack_nup_source{};
    std::optional<std::string> edit_nup_source{};
    std::optional<std::string> edit_nup_name{};
    std::optional<std::string> edit_nup_icon{};
    std::optional<std::string> edit_nup_version{};
    std::optional<std::string> edit_nup_publisher{};
    u16 port = Network::DefaultRoomPort;
    bool use_multiplayer = false;
    bool fullscreen = false;
    bool force_null_render = false;
    bool force_single_core = false;
    bool print_version = false;
    bool print_help = false;
    bool launch_hlaunch = false;
    bool launch_qlaunch = false;
    bool launch_setup = false;
};

const char* LaunchShortcutLongOption(const char* arg) noexcept;

LaunchParams ParseLaunchParams(Core::System& system, int argc, char *argv[], wchar_t *argv_w[]) noexcept;
void ApplyLaunchParams(LaunchParams const& lp) noexcept;

}
