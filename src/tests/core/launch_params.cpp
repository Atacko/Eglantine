// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/core.h"
#include "core/launch_params.h"

namespace {

Core::LaunchParams ParseArgs(Core::System& system, std::initializer_list<const char*> args) {
    std::vector<std::string> storage;
    storage.reserve(args.size());
    for (const char* arg : args) {
        storage.emplace_back(arg);
    }
    std::vector<char*> argv;
    argv.reserve(storage.size());
    for (auto& arg : storage) {
        argv.push_back(arg.data());
    }
    return Core::ParseLaunchParams(system, static_cast<int>(argv.size()), argv.data(), nullptr);
}

} // Anonymous namespace

TEST_CASE("Launch params: shortcut tokens map to long options", "[core][launch]") {
    REQUIRE(std::string_view{Core::LaunchShortcutLongOption("-qlaunch")} == "--qlaunch");
    REQUIRE(std::string_view{Core::LaunchShortcutLongOption("-hlaunch")} == "--hlaunch");
    REQUIRE(std::string_view{Core::LaunchShortcutLongOption("-setup")} == "--setup");
    CHECK(Core::LaunchShortcutLongOption("--qlaunch") == nullptr);
    CHECK(Core::LaunchShortcutLongOption("-q") == nullptr);
    CHECK(Core::LaunchShortcutLongOption("qlaunch") == nullptr);
    CHECK(Core::LaunchShortcutLongOption("/games/main.nsp") == nullptr);
}

TEST_CASE("Launch params: legacy launch shortcuts are parsed", "[core][launch]") {
    Core::System system;

    SECTION("legacy single dash forms") {
        const auto qlaunch = ParseArgs(system, {"eglantine", "-qlaunch"});
        CHECK(qlaunch.launch_qlaunch);
        CHECK_FALSE(qlaunch.launch_hlaunch);
        CHECK_FALSE(qlaunch.launch_setup);
        CHECK(qlaunch.filepath.empty());

        const auto hlaunch = ParseArgs(system, {"eglantine", "-hlaunch"});
        CHECK(hlaunch.launch_hlaunch);
        CHECK_FALSE(hlaunch.launch_qlaunch);

        const auto setup = ParseArgs(system, {"eglantine", "-setup"});
        CHECK(setup.launch_setup);
        CHECK_FALSE(setup.launch_qlaunch);
    }

    SECTION("long forms") {
        CHECK(ParseArgs(system, {"eglantine", "--qlaunch"}).launch_qlaunch);
        CHECK(ParseArgs(system, {"eglantine", "--hlaunch"}).launch_hlaunch);
        CHECK(ParseArgs(system, {"eglantine", "--setup"}).launch_setup);
    }

    SECTION("-qlaunch is not split into -q -l -a -u nch") {
        const auto lp = ParseArgs(system, {"eglantine", "-qlaunch"});
        CHECK_FALSE(lp.selected_user.has_value());
        CHECK(lp.filepath.empty());
        CHECK_FALSE(lp.fullscreen);
    }

    SECTION("combined with other options and a game path") {
        const auto lp = ParseArgs(system, {"eglantine", "-f", "-qlaunch", "/games/main.nsp"});
        CHECK(lp.fullscreen);
        CHECK(lp.launch_qlaunch);
        CHECK(lp.filepath == "/games/main.nsp");
        CHECK_FALSE(lp.selected_user.has_value());
    }

    SECTION("after -- the legacy token is still accepted") {
        const auto lp = ParseArgs(system, {"eglantine", "-f", "--", "-qlaunch"});
        CHECK(lp.fullscreen);
        CHECK(lp.launch_qlaunch);
        CHECK(lp.filepath.empty());
    }

    SECTION("plain game paths are unchanged") {
        const auto lp = ParseArgs(system, {"eglantine", "/games/main.nsp"});
        CHECK(lp.filepath == "/games/main.nsp");
        CHECK_FALSE(lp.launch_qlaunch);
    }
}
