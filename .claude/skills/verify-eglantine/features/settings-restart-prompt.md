# Settings restart prompt

## Sub-features

- Compare applied settings with the previous snapshot on **OK** or **Apply**.
- Prompt for an emulator restart when a setting requires restarting Eglantine.
- Prompt for a game restart only while a game is running.
- Default to **Later** and treat Escape as **Later**.
- Save the configuration before the frontend acts on **Restart Now**.
- Suppress the prompt for unchanged values, round-trip changes, and
  `RestartRequirement::None` settings.

## How to get to it (user POV)

Open **Emulation > Configure...** (`Ctrl+,`) or **Emulation > Configure Current
Game...** (`Ctrl+.`). Change a setting that requires a restart, then press
**OK** or **Apply**. Examples on the GPU page are the performance switches
written to `nx2_switches.txt`, or the driver shader cache options. The restart
prompt appears over the configuration dialog. Press **Restart Now** or
**Later**.

## Driving it with qt-ui-tests

Build and run the target with an isolated evidence directory:

```sh
cmake -S . -B build -DYUZU_QT_UI_TESTS=ON
ninja -C build -j"$(nproc)" qt-ui-tests
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests
```

Focused test functions:

```sh
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  restartPromptShowsEmulatorRestartAndAccepts
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  restartPromptDefaultsToLaterOnEscape
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  gameRestartPromptReturnsGameWhenRunning
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  configSavePersistsChangedSetting
```

The production seam is `ConfigurationShared::AskRestart(parent, changes,
game_running)` in `src/yuzu/configuration/configuration_shared.cpp`. It takes a
`Settings::RestartChanges` from `Settings::CompareSettings`, creates a
`QMessageBox` with title `Restart Required`, and returns `RestartChoice::Emulator`,
`RestartChoice::Game`, or `RestartChoice::Later`. Tests schedule a
`QTimer::singleShot(0, ...)` callback, locate the visible modal `QMessageBox`,
read its title, text, buttons, and default button, grab a screenshot, and click
the real button with `QTest::mouseClick` or send Escape with `QTest::keyClick`.

Selectors and expected values:

- `restartRequiredDialog`, title `Restart Required`.
- `restartNowButton`, text `Restart Now`, returns `Emulator` or `Game`.
- `restartLaterButton`, text `Later`, default and escape button, returns
  `Later`.
- Emulator text contains `Restart Eglantine now?`; with a running game it also
  contains `Restarting Eglantine stops the running game.`
- Game-only text contains `Restart the game now?` and appears only when
  `game_running` is true.

`SettingsRestartUiTest::configSavePersistsChangedSetting()` constructs the real
`QtConfig`, changes `Settings::values.private_driver_shader_cache`, calls
`QtConfig::SaveAllValues()`, and checks the isolated `qt-config.ini` contains
the changed value. The frontend wiring in `MainWindow::OpenConfigureDialog`
connects `ConfigureDialog::RestartEmulatorRequested` and
`RestartGameRequested` to `config->SaveAllValues()` before the postponed
restart action. The same emit-and-save wiring exists for
`ConfigurePerGame` in `MainWindow::OpenPerGameConfiguration`.

## Gotchas

- The test process must set `XDG_CONFIG_HOME`, `XDG_DATA_HOME`,
  `XDG_CACHE_HOME`, `HOME`, and its working directory inside a temporary
  directory before calling `Common::FS::CreateEdenPaths()`. The target's
  `main` does this; do not add tests that create `QtConfig` outside that
  isolation.
- `Config::Initialize` calls `CreateParentDir`, so the isolated XDG root must
  exist before `QtConfig` is constructed. `CreateEdenPaths()` creates it.
- `AskRestart` returns immediately when a change only requires a game restart
  and no game is running; no dialog is shown.
- The prompt is modal and blocks in `QMessageBox::exec()`. Schedule the driver
  callback with `QTimer::singleShot(0, ...)` before calling `AskRestart`.
- `QT_QPA_PLATFORM=offscreen` emits `This plugin does not support
  propagateSizeHints()`; that warning is expected and does not fail the test.
- Keep the evidence directory outside the repository and outside the user's real
  config. `QWidget::grab()` requires a visible widget, so capture after the
  dialog is shown and before clicking a button.
