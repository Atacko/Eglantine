# Per-game settings

## Sub-features

- Open game properties from the game list or **Emulation > Configure Current
  Game...**.
- Apply per-game graphics, CPU, audio, input profile, network, add-on, and
  applet overrides.
- Save overrides to `custom/<titleid>.ini` under the isolated config directory.
- Compare the applied per-game snapshot and prompt for a game or emulator
  restart with the same dialog as global settings.
- Restore global settings after the dialog closes.

## How to get to it (user POV)

Select a game in the game list, then choose **Emulation > Configure Current
Game...** (`Ctrl+.`), or right-click the game and open its properties. The
dialog title is **Properties**. Change a setting on a tab such as **System**,
**CPU**, **Graphics**, **Audio**, or **Input Profiles**, then press **OK** or
**Apply**.

## Driving it with qt-ui-tests

The configuration logic lives in `ConfigurePerGame` in
`src/yuzu/configuration/configure_per_game.cpp`. Its `ApplyConfiguration()`
calls the setting tabs, saves the per-game file through `QtConfig`, captures
`Settings::CaptureSettings` for `Settings::values.linkage` and
`UISettings::values.linkage`, compares against `applied_settings`, and calls
`RequestRestart(changes)`. `RequestRestart` uses
`ConfigurationShared::AskRestart(this, changes, system.IsPoweredOn())` and
emits `RestartEmulatorRequested` or `RestartGameRequested`.

Use the existing `SettingsRestartUiTest` cases for the prompt and config save
behavior:

```sh
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  gameRestartPromptReturnsGameWhenRunning
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  configSavePersistsChangedSetting
```

The per-game config file path is
`$XDG_CONFIG_HOME/eglantine/custom/<titleid>.ini` where `<titleid>` is the
16-digit uppercase hexadecimal title id, or the filename when the title id is
zero. A future in-process test should construct a `QtConfig` with
`Config::ConfigType::PerGameConfig`, save a setting, and assert the file path
and persisted key inside the isolated temporary directory. A full
`ConfigurePerGame` test also needs a real game file, `Core::System`,
`InputCommon::InputSubsystem`, and `VkDeviceInfo::Record` data; add that only
when the test has a small fixture and does not start emulation.

## Gotchas

- `Settings::SetConfiguringGlobal(false)` is called before constructing
  `ConfigurePerGame`; restore the global state with
  `Settings::RestoreGlobalState(...)` when a test drives the real dialog.
- A game-only restart change prompts only when `system.IsPoweredOn()` is true.
  A per-game dialog opened while no game runs still saves the override and
  returns `Later` without a prompt for a game-only change.
- The per-game dialog needs a title id and a game file to populate metadata and
  tabs. Do not invent a fake `Core::System` path that bypasses the real loader
  if the feature under test is the per-game file flow.
- `ConfigurePerGame` writes `game_properties_size` into the isolated
  `qt-config.ini` during destruction; keep the temporary config root alive for
  the whole test.
- Do not load or modify the user's real `custom/` directory. Create the
  per-game config root inside the test's temporary XDG config directory.
