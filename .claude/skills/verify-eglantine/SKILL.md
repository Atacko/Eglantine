---
name: verify-eglantine
description: "Drive the Eglantine Qt Widgets frontend with isolated offscreen Qt Test runs, prove user-facing settings and restart-prompt behavior, capture evidence, and clean up. Use when verifying a Qt dialog, setting, or other desktop frontend behavior."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Verify Eglantine Qt UI

Use this skill to exercise real Eglantine Qt Widgets code without touching the
user's Eglantine configuration. The primary surface is `src/yuzu/` and
`src/qt_common/`; `eden-cli` and Android are separate surfaces. In-process Qt
Test runs cover widgets and dialogs. Full-window external automation with
Xvfb, AT-SPI, or xdotool is not implemented and remains a future option.

## Launch

Enable the Qt UI test target in the existing build directory, or in a new test
build:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DYUZU_TESTS=ON -DYUZU_QT_UI_TESTS=ON
ninja -C build -j"$(nproc)" qt-ui-tests
```

Reuse an existing configured build directory by running only
`cmake -S . -B build -DYUZU_QT_UI_TESTS=ON`. The option depends on `ENABLE_QT`
and `YUZU_TESTS`; normal release and CLI-only builds leave it `OFF`.

The executable is `build/bin/qt-ui-tests`. It is an isolated Qt Widgets app
using `Qt6::Test`; its `main` creates a `QTemporaryDir`, sets
`XDG_CONFIG_HOME`, `XDG_DATA_HOME`, `XDG_CACHE_HOME`, `HOME`, and the working
directory inside it, then calls `Common::FS::CreateEdenPaths()`. Launch it with
the offscreen platform and an evidence directory:

```sh
RUN=/tmp/eglantine-ui-run
mkdir -p "$RUN/evidence"
QT_QPA_PLATFORM=offscreen EGLANTINE_UI_EVIDENCE_DIR="$RUN/evidence" \
  ./build/bin/qt-ui-tests
```

Use `.claude/skills/verify-eglantine/scripts/run-ui-test.sh` to create the run
directory, evidence directory, isolated `TMPDIR`, and `test.log` in one step.
A ready run prints the Qt Test banner `Start testing of SettingsRestartUiTest`
and finishes with `Totals: N passed, 0 failed`. The test process exits with
status 0. No Eglantine process should remain after the command returns.

To launch the full Qt app manually against isolated paths (optional manual
check, not scripted automation), start it in the foreground under a timeout:

```sh
RUN=/tmp/eglantine-ui-run
mkdir -p "$RUN/scratch/config" "$RUN/scratch/data" "$RUN/scratch/cache" "$RUN/evidence"
env HOME="$RUN/scratch" XDG_CONFIG_HOME="$RUN/scratch/config" \
  XDG_DATA_HOME="$RUN/scratch/data" XDG_CACHE_HOME="$RUN/scratch/cache" \
  QT_QPA_PLATFORM=offscreen timeout 20 ./build/bin/eglantine \
  > "$RUN/evidence/app.log" 2>&1
```

If you start the app in the background, write its PID to
`$RUN/eglantine.pid` and stop only that PID through `cleanup.sh`. Never point a
UI run at the real `~/.config/eglantine` or `~/.local/share/eglantine` paths.

## Doctor

Run the read-only doctor before launching:

```sh
.claude/skills/verify-eglantine/scripts/doctor.sh
```

It checks that `build/bin/qt-ui-tests` and `build/bin/eglantine` exist, reads
`build/CMakeCache.txt` for `ENABLE_QT`, `BUILD_TESTING`, `YUZU_TESTS`, and
`YUZU_QT_UI_TESTS`, reports the build version from
`build/src/common/scm_rev.cpp`, runs `qt-ui-tests -functions` with
`QT_QPA_PLATFORM=offscreen` to verify the Qt platform plugin and Qt Test
startup, prints the temp config paths in effect, and checks for a recorded PID
in the run directory without killing it. The doctor exits nonzero when a
required binary, option, or Qt platform check is missing.

## Drive

Use Qt Test selectors and real widget signals. Run every test in the target:

```sh
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests
```

List or run one focused test function:

```sh
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests -functions
QT_QPA_PLATFORM=offscreen ./build/bin/qt-ui-tests \
  restartPromptShowsEmulatorRestartAndAccepts
```

Or use the wrapper for a focused evidence run:

```sh
.claude/skills/verify-eglantine/scripts/run-ui-test.sh \
  restartPromptShowsEmulatorRestartAndAccepts
```

The current Qt UI test seam is `ConfigurationShared::AskRestart` in
`src/yuzu/configuration/configuration_shared.cpp`. Tests drive the real modal
`QMessageBox` with `QTimer::singleShot`, inspect it with `QMessageBox` APIs,
click buttons with `QTest::mouseClick`, press escape with `QTest::keyClick`, and
check the returned `RestartChoice`. Use `QSignalSpy` for dialog signals such as
`ConfigureDialog::RestartEmulatorRequested` and
`ConfigureDialog::RestartGameRequested` when adding dialog-level tests. Use
`QWidget::findChild` with stable object names and accessible names as selectors.

Stable UI metadata used by the restart prompt:

- Dialog: `restartRequiredDialog`, title `Restart Required`.
- Accept button: `restartNowButton`, text `Restart Now`.
- Reject/default button: `restartLaterButton`, text `Later`.

Settings dialogs use `ConfigurationShared::AskRestart` from
`ConfigureDialog::RequestRestart` and `ConfigurePerGame::RequestRestart`.
Settings comparisons use `Settings::CaptureSettings` and
`Settings::CompareSettings` from `src/common/settings_restart.h`. The global
configuration file is `$XDG_CONFIG_HOME/eglantine/qt-config.ini`; per-game
configuration files are `$XDG_CONFIG_HOME/eglantine/custom/<titleid>.ini`; the
Performance GPU switches file is `$XDG_CONFIG_HOME/eglantine/nx2_switches.txt`.
In the isolated test process, these paths live under the test's
`QTemporaryDir`, not in your real configuration.

Feature-specific selectors and journeys are in `features/`.

## Evidence

A proof must exercise the real user path and capture the action, the resulting
state, and side effects. For the restart prompt flow, the target writes:

- `restart-prompt.txt`: dialog object name, title, text, button list, default
  button, clicked button, `game_running`, restart flags, and returned
  `RestartChoice` for each prompt case.
- `restart-prompt-emulator.png`, `restart-prompt-later.png`,
  `restart-prompt-game.png`, and `restart-prompt-emulator-running.png`:
  `QWidget::grab()` captures of the real `QMessageBox`.
- `qt-config.ini`: a copy of the isolated configuration file written by
  `QtConfig::SaveAllValues()` after changing
  `private_driver_shader_cache`, proving the setting persisted.
- `test.log` and the process exit status from `run-ui-test.sh`.

Store evidence under `$EGLANTINE_UI_EVIDENCE_DIR` (the wrapper uses
`$EGLANTINE_UI_RUN_DIR/evidence` or a new `/tmp/eglantine-ui-*` directory). Do
not write evidence into the repository or into the user's real Eglantine
config. Claim only what the run output and files show. A passing test must
assert the expected dialog text, button set, default button, resulting restart
choice, and saved configuration value; do not weaken a journey to make a test
pass and report any failure output verbatim.

## Cleanup

The Qt UI test process removes its own `QTemporaryDir` on normal exit. For a
run created with the wrapper, or for a manually launched app with a recorded
PID, remove scratch data and stop only the recorded process:

```sh
.claude/skills/verify-eglantine/scripts/cleanup.sh /tmp/eglantine-ui-run
```

Cleanup removes `$RUN/scratch` and the config/data/cache paths inside it. If
`$RUN/eglantine.pid` names a live process whose command is `eglantine`, cleanup
terminates that PID and waits before force-killing it. It never kills processes
by name. Evidence under `$RUN/evidence` is preserved; confirm it still exists
after cleanup. Remove run directories you no longer need manually.

## Helpers

All helpers are executable under `.claude/skills/verify-eglantine/scripts/`:

```sh
.claude/skills/verify-eglantine/scripts/doctor.sh
.claude/skills/verify-eglantine/scripts/run-ui-test.sh [test-function-or-args...]
.claude/skills/verify-eglantine/scripts/cleanup.sh /tmp/eglantine-ui-run
```

`run-ui-test.sh` accepts `--run-dir DIR` before Qt Test arguments. It sets
`QT_QPA_PLATFORM=offscreen` when the variable is empty, sets
`EGLANTINE_UI_EVIDENCE_DIR`, sets an isolated `TMPDIR` under the run scratch
directory, tees output to `$RUN/evidence/test.log`, and returns the Qt Test exit
status. `doctor.sh` accepts `EGLANTINE_UI_RUN_DIR` (default
`/tmp/eglantine-ui-run`).
