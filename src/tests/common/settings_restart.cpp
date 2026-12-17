// SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
// SPDX-License-Identifier: GPL-3.0-or-later

#include <algorithm>
#include <memory>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "common/settings.h"
#include "common/settings_restart.h"

namespace {

bool Contains(const Settings::RestartChanges& changes, const std::string& key) {
    return std::ranges::find(changes.changed, key) != changes.changed.end();
}

}

TEST_CASE("Restart requirements classify settings by restart scope", "[settings][restart]") {
    auto settings = std::make_unique<Settings::Values>();

    using Settings::RestartRequirement;
    CHECK(settings->graphics_path.Restart() == RestartRequirement::Game);
    CHECK(settings->renderer_backend.Restart() == RestartRequirement::Game);
    CHECK(settings->resolution_setup.Restart() == RestartRequirement::Game);
    CHECK(settings->nx2_render_target.Restart() == RestartRequirement::Game);
    CHECK(settings->rng_seed_enabled.Restart() == RestartRequirement::Game);
    CHECK(settings->rng_seed.Restart() == RestartRequirement::Game);
    CHECK(settings->mcp_debug_server.Restart() == RestartRequirement::Game);

    CHECK(settings->volume.Restart() == RestartRequirement::None);
    CHECK(settings->gpu_accuracy.Restart() == RestartRequirement::None);
    CHECK(settings->log_filter.Restart() == RestartRequirement::None);
    CHECK(settings->enable_mcp_server.Restart() == RestartRequirement::None);
    CHECK(settings->mcp_port.Restart() == RestartRequirement::None);

    CHECK(settings->private_driver_shader_cache.Restart() == RestartRequirement::Emulator);
    CHECK(settings->driver_shader_cache_size.Restart() == RestartRequirement::Emulator);
    CHECK(settings->perform_vulkan_check.Restart() == RestartRequirement::Emulator);
}

TEST_CASE("Actual changes request matching restarts", "[settings][restart]") {
    auto settings = std::make_unique<Settings::Values>();
    const auto before = Settings::CaptureSettings({&settings->linkage});

    settings->volume.SetValue(80);
    settings->log_filter.SetValue("*:Debug");
    settings->resolution_setup.SetValue(Settings::ResolutionSetup::Res2X);
    settings->private_driver_shader_cache.SetValue(false);

    const auto after = Settings::CaptureSettings({&settings->linkage});
    const auto changes = Settings::CompareSettings(before, after);

    CHECK(changes.RequiresEmulatorRestart());
    CHECK(changes.RequiresGameRestart());
    CHECK(changes.RequiresAnyRestart());
    CHECK(Contains(changes, "resolution_setup"));
    CHECK(Contains(changes, "private_driver_shader_cache"));
    CHECK_FALSE(Contains(changes, "volume"));
    CHECK_FALSE(Contains(changes, "log_filter"));
}

TEST_CASE("Unchanged and round-trip settings request no restart", "[settings][restart]") {
    auto settings = std::make_unique<Settings::Values>();
    const auto before = Settings::CaptureSettings({&settings->linkage});

    const auto original = settings->resolution_setup.GetValue();
    const auto other = original == Settings::ResolutionSetup::Res1X
                           ? Settings::ResolutionSetup::Res2X
                           : Settings::ResolutionSetup::Res1X;
    settings->resolution_setup.SetValue(other);
    settings->resolution_setup.SetValue(original);
    settings->volume.SetValue(40);
    settings->log_filter.SetValue("*:Debug");

    const auto after = Settings::CaptureSettings({&settings->linkage});
    const auto changes = Settings::CompareSettings(before, after);

    CHECK(changes.Empty());
    CHECK_FALSE(changes.RequiresEmulatorRestart());
    CHECK_FALSE(changes.RequiresGameRestart());
    CHECK_FALSE(changes.RequiresAnyRestart());
}

TEST_CASE("Additional restart sources compare actual values", "[settings][restart]") {
    Settings::SettingsSnapshot before;
    Settings::CaptureSettingValue(before, "nx2_switches", "EDEN_NX2_SPLIT=2\n",
                                  Settings::RestartRequirement::Emulator);
    Settings::CaptureSettingValue(before, "game_option", "0", Settings::RestartRequirement::Game);

    auto after = before;
    Settings::CaptureSettingValue(after, "nx2_switches", "EDEN_NX2_SPLIT=2\nEDEN_NX2_FOO=1\n",
                                  Settings::RestartRequirement::Emulator);
    Settings::CaptureSettingValue(after, "game_option", "1", Settings::RestartRequirement::Game);
    const auto changes = Settings::CompareSettings(before, after);

    CHECK(changes.RequiresEmulatorRestart());
    CHECK(changes.RequiresGameRestart());
    CHECK(Contains(changes, "nx2_switches"));
    CHECK(Contains(changes, "game_option"));

    const auto unchanged = Settings::CompareSettings(after, after);
    CHECK(unchanged.Empty());

    Settings::SettingsSnapshot none_before;
    Settings::CaptureSettingValue(none_before, "none_option", "0",
                                  Settings::RestartRequirement::None);
    auto none_after = none_before;
    Settings::CaptureSettingValue(none_after, "none_option", "1",
                                  Settings::RestartRequirement::None);
    CHECK(Settings::CompareSettings(none_before, none_after).Empty());
}

TEST_CASE("Default restart requirements follow their linkage", "[settings][restart]") {
    struct DefaultGameSettings {
        Settings::Linkage linkage{0, Settings::RestartRequirement::Game};
        Settings::SwitchableSetting<bool> live{linkage, false, "live", Settings::Category::Core,
                                               Settings::Specialization::Default, true, true};
        Settings::SwitchableSetting<bool> startup{linkage, false, "startup",
                                                  Settings::Category::Core};
    };
    struct DefaultUiSettings {
        Settings::Linkage linkage{1000, Settings::RestartRequirement::None};
        Settings::Setting<bool> ui{linkage, false, "ui", Settings::Category::UiGeneral};
        Settings::Setting<bool> emulator{linkage,
                                         false,
                                         "emulator",
                                         Settings::Category::UiGeneral,
                                         Settings::Specialization::Default,
                                         true,
                                         false,
                                         nullptr,
                                         Settings::RestartRequirement::Emulator};
    };

    DefaultGameSettings game;
    CHECK(game.live.Restart() == Settings::RestartRequirement::None);
    CHECK(game.startup.Restart() == Settings::RestartRequirement::Game);

    DefaultUiSettings ui;
    CHECK(ui.ui.Restart() == Settings::RestartRequirement::None);
    CHECK(ui.emulator.Restart() == Settings::RestartRequirement::Emulator);
}
