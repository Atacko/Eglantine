# Controller configuration

## Sub-features

- Configure players 1 through 8, connected state, and controller type.
- Edit keyboard and controller mappings, analog sticks, motion, and rumble.
- Manage input profiles and restore defaults or clear bindings.
- Configure advanced touchscreen, motion/touch, ring controller, camera, and
  vibration options.
- Open the controller menu from **Tools > Launch Controller** or the configured
  hotkey.

## How to get to it (user POV)

Open **Emulation > Configure...**, select **Controls** in the sidebar, then
choose a **Player 1** through **Player 8** tab or **Advanced**. Edit the binding
rows or use the profile controls. Press **OK** or **Apply** to save.

## Driving it with qt-ui-tests

The Controls page is `ConfigureInput` in
`src/yuzu/configuration/configure_input.cpp` with `configure_input.ui` tab
names **Player 1** through **Player 8** and **Advanced**. `ConfigureInputPlayer`
owns each player's controls. Input settings are saved under the `[Controls]`
section of `qt-config.ini`; input profiles live under the isolated config
`input/` directory through `Config::ConfigType::InputProfile`.

`ConfigureInput` needs `Core::System`, `InputCommon::InputSubsystem`, and
`HIDCore` from the system to initialize devices and player controllers. The
current `qt-ui-tests` target covers the restart-prompt seam shared by settings
dialogs, not the full input dialog. A focused future test should create a small
`Core::System` or a narrow widget fixture, initialize `ConfigureInput` with an
isolated input subsystem, click a binding control or profile action with
`QTest`, and assert the saved `[Controls]` entry in the isolated config file.
Keep the input backend deterministic and do not require physical controllers.

## Gotchas

- `ConfigureInput::Initialize` uses `system.HIDCore()` and an input subsystem;
  constructing the dialog without them leaves player tabs uninitialized.
- Input profiles are separate files under the isolated config `input/`
  directory; cleanup must remove the temporary config root, never the user's
  profile directory.
- Controller binding changes may use click-to-listen modal widgets. Drive them
  with `QTimer::singleShot(0, ...)` callbacks and send keys with
  `QTest::keyClick`, not hard-coded sleeps.
- Hotkey and controller changes can emit restart-related frontend actions in
  other paths; keep verification on the settings dialog and check the config
  file and visible widget state instead of starting emulation.
- Never write to the user's real `qt-config.ini`, `input/`, or SDL mappings
  during verification.
