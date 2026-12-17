# Eglantine Qt UI feature map

These feature files map user-facing Qt Widgets journeys to the real code paths
and selectors used by `verify-eglantine`. Run the target from the repository
root with an isolated evidence directory. Each entry names the current test
seam and the gaps that need a new in-process test.

| Feature | User surface | Current test seam | File |
| --- | --- | --- | --- |
| Settings restart prompts | **Emulation > Configure...** and **Configure Current Game...** | Covered by `qt-ui-tests` (`SettingsRestartUiTest`) | [settings-restart-prompt.md](./settings-restart-prompt.md) |
| Per-game settings | **Emulation > Configure Current Game...** | `AskRestart` seam and per-game `QtConfig` paths; full dialog needs a game file | [per-game-settings.md](./per-game-settings.md) |
| Performance GPU and shader pages | **Emulation > Configure... > Performance** | Snapshot comparison seam, `nx2_switches` fingerprint; widget page needs Vulkan records | [performance-gpu-settings.md](./performance-gpu-settings.md) |
| Game list | Main window game list | Main window actions and `UIGameList` config keys; full window needs a game directory | [game-list.md](./game-list.md) |
| Controller configuration | **Emulation > Configure... > Controls** | `ConfigureInput` / `Controls` config section; full dialog needs HID and input subsystems | [controller-configuration.md](./controller-configuration.md) |

Start with [settings-restart-prompt.md](./settings-restart-prompt.md) because it
is the first journey wired into the Qt UI test target. Every new journey must
keep the production path, use isolated temp config paths, and capture action
plus resulting state as evidence.
