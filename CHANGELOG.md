# Changelog

All notable changes to Eglantine are documented here. Each release's notes are taken from its
`## [X.Y.Z]` section (release candidates use the section of the version they are a candidate for).
New entries go under `## [Unreleased]`; `tools/ci/bump-version.sh` turns them into a version section.

## [Unreleased]

- Switch 2 built-in font descriptors now return each font's offset and size in the fields the SDK reads, so titles load the standard, extension and language fonts correctly; missing controller and system icons such as Kirby Air Riders' GameShare prompt draw again.
- Closing the window no longer hangs when the emulation thread misses a stop: the frontend asks
  the CPU timing and GPU loops to stop cooperatively, waits on the worker's own event instead of
  `QThread::terminate()`, and exits after a bounded wait if the worker is stuck (#1005)
- The Home Menu shortcut now opens: `-qlaunch` was parsed as `-q -l -a -u nch`, and the long forms (`--qlaunch`, `--hlaunch`, `--setup`) are now accepted.
- New **Start in Home Menu** general setting that boots the firmware Home Menu fullscreen on startup, falling back to the game list when firmware or keys are missing.

## [1.0.1] - 2026-12-11

### Downloads and updates

- Release files now carry the release version in their names, for example
  `eglantine_v1.0.1_windows-x86_64.zip` instead of `eglantine-windows-x86_64.zip`, so downloads
  from different releases no longer share one name.
- The built-in updater recognises both the versioned and the previous names. v1.0.1 also publishes
  the previous names once, so builds released before this change can still update to it.
- The Linux AppImage self-update feed follows the versioned `.zsync` file of the newest release.

## [0.1.0] - 2026-12-10

The first stable release of Eglantine, a Switch 2 (NX2) emulator.

### Highlights

- Added the native NVN graphics path (VTX-HLE) with a fully native Ampere shader frontend; it can
  be selected per game next to the emulated GPU.
- Large performance gains on Mario Kart World, Ocarina of Time, Splatoon Raiders, Hyrule Warriors:
  Age of Imprisonment and Yoshi and the Mysterious Book.
- Redesigned home screen: carousel mode, custom backgrounds, icons and card art, resizable
  sidebars, and a game details sidebar with SteamGridDB artwork search.
- Added HD Rumble and DualSense haptics support (RenHDrum 0.5.0), with input settings and a test
  dialog that plays a rumble demo.
- New performance overlay showing hardware, temperature, host threads and GPU/CPU sampling, with
  reorderable rows and position options.
- New consistent themes with system theme detection, Lucide icons across the UI, and a default
  dark theme.
- Added translations to builds, and Star Fox compatibility including its supported 60 FPS patch.
- Added Nix builds and a NixOS module that installs the controller udev rules.
- Changed the data directory from `eden` to `eglantine`, with migration from the old folders.

### Graphics and performance

- Native Ampere frontend: corrected control flow, instruction lowering and register remapping
  (SHF.L.U32.HI, TLD4 with AOFFI, SULD/SUST/SUATOM on 1D buffers, dynamic descriptor strides,
  indexed jump tables, lane-masked moves, mesh and task shader dispatch).
- Ocarina of Time: fixed floating trees and black foliage on NVIDIA, petal depth, Hyrule Market
  performance, texture-handle remaps and the Hookshot shader lowerings.
- Splatoon Raiders: fixed the cyan taint and decoloration, fully backed the ink mask, preserved
  opaque depth for water materials and sped up the one-time level bakes.
- Hyrule Warriors: Age of Imprisonment: lowered the gloom decal shader and added a docked-mode
  game preset.
- Yoshi and the Mysterious Book: lowered the native level upscaler programs and fixed CPU read
  ordering and synchronization.
- Mario Kart World: fixed texture streaming, window filters, frame pacing and the bloom mip-chain
  alias, and fixed the cold-cache freeze.
- Star Fox: added audio and shader support, the captured cutscene colour pair, the DLSS spatial
  replacement passes and the docked cutscene network stand-in.
- ASTC: ASTC→BC1/BC3 transcode in a single compute dispatch, Smart BC stand-ins per channel class,
  a BC7 GPU encoder, faster block decoding and a bound on transcode scratch memory.
- Vulkan: handle rejected guest shader modules by status, preserve packed depth-stencil and point
  blit semantics, match guest tessellation/rasterization/multisample state, normalize rectangle
  coordinates and expose additional graphics device features.
- Graphics pipeline library: share pipeline layouts, compile shared library parts in parallel,
  create saved layouts at boot and keep disk caches across version bumps.
- Reduced shader rebuilds and pipeline-compile waits, with queued translation during waits and
  precaching on the shader build budget.
- Sparse memory: share pages mapped to the same guest bytes, release destroyed GPU memory backing,
  reset tiles only after earlier work and keep zero-block sparse images across tile unmaps.
- AMD: recommend the host fence wait (`EDEN_NX2_FENCE_WAIT=host`), skip the fused ASTC transcode on
  the proprietary driver and use the compute mesh fallback.
- NVIDIA: decode the driver version for the VIDS check.

### Compatibility and formats

- Xenoblade Chronicles 2 Switch 2 Edition now boots (128 GiB alias region, 4 KiB window alignment
  and sysmix stream direction).
- Donkey Kong Bananza: game presets, post-processing map, audio device recovery and video fallback.
- Switch 2 Edition DLC is resolved across title IDs; bundled NUP DLC is mounted with its edition
  metadata.
- NUP v1.1: several programs per container, add-on versions preserved when extracting, and
  multi-program dumps converted to and booted as `.nx`.
- Added `.nx` archive support.
- Added music extraction: choose the tracks and write Opus with clean names, folders and tags.
- Audio: fixed the Song of Time ADPCM decoder, serialized Opus mailbox requests and recovered
  SDL3/Cubeb streams after device loss while preserving paused samples.
- Added a microphone implementation.
- Added Discord Rich Presence through a new IPC client.
- Added a session timer option and fullscreen on launch.

### UI and frontends

- Game list: card layout, movable and resizable path column, faster discovery with unreadable files
  skipped, and a tidier context menu.
- New loading screen with the game icon, title and pipeline ETA, and shader compilation shown over
  gameplay.
- Home customization sidebar, custom artwork and icons, theme-tinted placeholders, and fixed
  background sizing and resetting.
- Reworked Updates tab with an experimental builds folder and a tester build version manager.
- Migration from legacy emulator data and screenshot folders.
- Fixed the closing-software dialog theme, the Wayland window resize, settings overflow on short
  windows, and Unicode paths in desktop file workflows.
- Added an Android build with the branded UI, NUP tools and `.nx` archive discovery.

### Settings

- Added the VRAM reserve (`vram_reserve_mib`), mesh/task shader mode, graphics pipeline library
  and Smart BC stand-in options.
- Added the per-game graphics path (Emulated GPU or NVN) and game presets for Mario Kart World,
  Ocarina of Time, Donkey Kong Bananza, Hyrule Warriors and Yoshi.

### Reliability

- The emulator builds and runs without C++ exceptions in core, audio, input, network and parts of
  Dynarmic; failures now return through status and typed errors instead of terminating.
- Dynarmic: return x64 code generation failures to the JIT and correct ARM arithmetic and system
  register behavior.
- Contained loader and frontend failures (NX sources and catalogues, Qt, web and MCP input, game
  list discovery).
- Added a built-in MCP server and expanded the live debug server with frame and draw captures.

### Builds and CI

- Added Android arm64 APK builds.
- Added Nix builds and a NixOS module for the controller udev rules.
- Updated the macOS runner to 26, the Windows runner to 2025 and the non-builder runners to 26.04.
- Fixed Windows PGO builds and annotated real compiler errors on build failures.
- Added daily build notifications and release pings.
