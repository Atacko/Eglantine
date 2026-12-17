# Performance GPU and shader settings

## Sub-features

- **Performance > GPU** lists vendor-recommended launch switches with status
  text, tooltips, and **Select Recommended** / **Select None** buttons.
- GPU switches are saved to `nx2_switches.txt` under the user config directory
  and take effect on the next emulator start.
- Applying a GPU switch change adds an extra `nx2_switches` fingerprint with
  `RestartRequirement::Emulator` and prompts for an emulator restart.
- **Performance > Shaders** contains compilation and cache settings, including
  driver shader cache options that also require an emulator restart.
- **Performance > RAM** contains JIT code cache settings.

## How to get to it (user POV)

Open **Emulation > Configure...**, choose **Performance** in the sidebar, then
select the **GPU**, **Shaders**, or **RAM** tab. On **GPU**, hover a flag for
details and tick or untick switches, or use **Select Recommended** or **Select
None**. Press **OK** or **Apply**. When a restart-required switch changed,
Eglantine shows the **Restart Required** prompt.

## Driving it with qt-ui-tests

The page code is `ConfigurePerformance`, `ConfigureGpu`, `ConfigureShaders`,
and `ConfigureRam` in `src/yuzu/configuration/configure_performance.cpp`.
The GPU page sets accessible name `GPU` and creates a `QFrame` named
`performanceOptions` with a divider named `performanceOptionsDivider`. Each
switch is a `QCheckBox` whose text comes from the feature title in
`ConfigurePerformance`; status labels show `Recommended`, `Optional`,
`Unsupported`, or `Set by environment`.

The snapshot seam is already covered by
`SettingsRestartUiTest::snapshotClassifiesRestartRequirements()` and the
existing Catch2 `[settings][restart]` tests. In the Qt dialog,
`ConfigureDialog::CaptureState()` adds:

```cpp
Settings::CaptureSettingValue(snapshot, "nx2_switches",
                              performance_state->Fingerprint(),
                              Settings::RestartRequirement::Emulator);
```

A full `ConfigureGpu` test needs Vulkan device records because the constructor
checks driver extensions and vendor id. Add a small device-record fixture or
pass an empty record list when the assertions do not depend on hardware
detection. Use `QTest::mouseClick` on the switch checkbox, inspect the status
label text, and verify `Performance::State::SwitchFilePath()` writes the
expected block under the isolated config directory. Keep the evidence copy of
`nx2_switches.txt` if the test saves switches.

## Gotchas

- The GPU page marks switches unsupported or recommended based on the detected
  Vulkan device. On a machine with no detected graphics device the page shows a
  warning and may mark features unsupported; do not weaken assertions to hide
  hardware-dependent status.
- An environment variable with the same name as a switch overrides the file for
  that launch. Isolate environment variables when testing `State`.
- The `nx2_switches.txt` path is
  `$XDG_CONFIG_HOME/eglantine/nx2_switches.txt`; never write the user's real
  file during verification.
- The Performance GPU changes are captured as an emulator-restart source even
  though they live outside `Settings::values.linkage`; test both the switch
  file and the `Emulator` prompt result.
- The Shaders page reuses `ConfigurationShared::Widget`; locate controls by
  setting label or accessible name and avoid relying on generated restore
  button object names such as `RestoreButtonN` because the counter is global.
