# Changelog

All notable changes to Eglantine are documented here. Each release's notes are taken from its
`## [X.Y.Z]` section (release candidates use the section of the version they are a candidate for).
New entries go under `## [Unreleased]`; `tools/ci/bump-version.sh` turns them into a version section.

## [Unreleased]

## [1.1.0] - 2026-12-20

### Highlights

- Added experimental save states: save and load `.egss` files from the Emulation menu, with nine
  slots, hotkeys, Save State As / Load State From File, and restart-and-load from the game list.
  Save states are off by default and supported on both the emulated GPU and VTX-HLE.
- Added ScarletNX as an opt-in AArch64 CPU backend alongside Dynarmic, with Win64 support, build
  configurator selection, and Windows/Linux daily packages. Dynarmic remains the default.
- Major VTX-HLE replay, pipeline and memory performance work, plus new Switch 2 render target
  presets and broad fixes for Mario Kart World, Xenoblade Chronicles 2/3, Elden Ring, Persona 3
  Reload, Kirby and the Forgotten Land, and Tears of the Kingdom.
- Added native Windows fullscreen, viewport-fitting window presets, restart prompts for settings,
  and a reworked game library with shared views and transitions.

### Save states and determinism

- Save states capture guest memory, kernel objects and threads, service state, nvdrv and GPU
  state, audio and clocks to `.egss` files. Enable them under **Settings → System → Core →
  Enable save states (experimental)**; they are off by default and the setting is read when a
  game starts.
- The Emulation menu has **Save State** (`Shift+F5`), **Load State** (`Shift+F7`), slots 1–9
  with **Previous/Next Slot** (`Shift+F1`/`Shift+F2`), **Save State As**, **Load State From
  File**, and **Delete State in Current Slot**. Loading a state into a running session, or from
  the game list, offers to restart and load it during boot.
- Failed or refused saves open a warning dialog and keep the slot's previous state. States load
  into the same boot or a fresh boot of the same title, warn when loading a state written by
  another build (`EDEN_NX2_SAVESTATE_SAME_BUILD=1` restores the strict check), and work on
  VTX-HLE through the v3 `NVNH` section; states must load under the Graphics Path they were
  saved with, and virtual memory pools are refused.
- `eden-cli` gained save, load, rewind and retry environment switches for automated save-state
  testing, and the desktop app has `EDEN_NX2_SAVESTATE_LOAD` plus GUI test hooks.
- Added an opt-in deterministic single-core mode (`EDEN_NX2_DETERMINISTIC=1`, single-core and
  Vulkan only) and a determinism log and trace (`EDEN_NX2_DET_LOG`, `EDEN_NX2_DET_TRACE`) that
  hash guest state and record SVC/IPC work per present so two runs can be compared.

### Graphics and performance

- VTX-HLE replay now supports fast and delta draws for native vertex, mesh, handle and
  constant-buffer programs; caches descriptor, buffer, uniform and guest-page lookups; reuses
  storage-buffer lookups and uniform snapshots; batches bindings and command-list expansion;
  skips unchanged texture aliases and empty draws; and overlaps pipeline translation with
  command recording.
- NVN pipeline preparation prioritizes live draws and prepares shader stages ahead of use, while
  saved native pipeline recipes and graphics pipeline library parts are warmed only after a live
  fast link. Sparse texture residency, in-flight image retention, cold allocation reclaim and
  storage trimming are spread across presents and bounded by a scratch-memory budget.
- NVN texture work transcodes tiled ASTC directly to BC, uses 8x8 workgroups for ASTC→BC, batches
  sparse mip and tile uploads in bounded staging buffers, copies tracked compressed tiles
  directly, scans new ASTC data in place, and table-drives Smart BC classification. Split-pool
  imports bind directly and mirrored buffer write-back uses subgroup operations where available.
- Fixed VTX-HLE presentation for lower-left window origins and the native present
  vertical-inversion bit, carried the window origin with queued presents, applied Switch 2 GPU
  clock settings to timestamp intervals within a frame, and honoured the Real-time speed patch
  and Hyrule Warriors' frame interval on VTX-HLE presents. GPU Clocks scaling now only affects
  Switch 2 programs, so Switch 1 timestamp reports match `GET_GPU_TIME`.
- Emulated GPU work reduced native macro JIT instructions, coalesced read traps and skipped
  redundant buffer tracking, cut native address translation and DMA replay work, memoized buffer
  lookups, and read the TSC rate from the kernel without a trailing fence on clock reads. Padded
  Switch 2 color and depth targets now reuse images at their clip or square width (including
  Donkey Kong Bananza), padded native color targets stay in sync with mip level zero (fixing
  Tears of the Kingdom cloud ghosting), and Maxwell DMA copies images to split buffers through
  the fallback.
- Vulkan fixes include duplicate color attachments on masked draws (Breath of the Wild),
  retrying rejected saved pipeline caches with an empty cache, marking iterated blending dirty
  when toggled, keeping sampled NVN depth attachments read-only, waiting for in-flight image
  readbacks before guest reads (Persona 3 Reload), and anti-aliasing only the drawn area of
  handheld present images.
- Shader and geometry fixes: enabled native geometry on drivers that support it, rendered
  tessellated patches and resolved conditional texture handles, declared mesh/task payloads only
  when a task stage exists, converted mesh indirect draws inside render passes, ran lowered
  tensor programs on cooperative matrices, and fixed isoline geometry. Ampere lowering fixes
  cover `TEX.U` sampler indices, FFMA constant negation, local stores through uniform bases,
  dynamic texture indices with static samplers, native doubles and SGXT, jump tables skipped by
  calls or BRX, BMSK clamp mode, register-handle `SUST.P`/`SUATOM`, transform-feedback varying
  offsets, merged predicate absolute values, and unpacked `TEX` operands.
- Upscaling: when a game's DLSS network is replaced under VTX-HLE and NVIDIA DLSS is not used,
  FSR 3.1 now runs with the game's jitter, depth and motion vectors instead of the spatial FSR 1
  fallback; it follows pre-exposure, drops idle histories, creates NDSR images lazily, decodes
  sRGB appropriately and resets temporal history after rectangle blits.
- Switch 2 movie playback accounts for pauses and decoder backpressure; full-screen movies keep
  their 60 Hz pacing at higher speed limits, and storage read delays are applied per title
  (40 MB/s for Switch 1 and 100 MB/s for Hyrule Warriors: Age of Imprisonment), with
  `EDEN_NX2_FS_READ_MBPS` as an override.

### Compatibility and formats

- Mario Kart World LAN play works. VTX-HLE fixes keep sparse terrain tiles coherent, synchronize
  grass culling and scatter, recover wave masks from missing height tiles, preserve zero depth in
  the NVN wave mask, keep movies at their intended speed, shorten emulated-GPU waits and stop
  Linux flicker by keeping GPU-imported pages out of hole punching.
- Mario Kart World performance improves with early GPU submission and light-scene pacing, the GPU
  kept fed during long submissions, reduced pipeline and VRAM pressure (fast-linked pipelines
  kept on the proprietary AMD driver; NVIDIA devices with up to 8 GiB VRAM skip speculative
  library warmup and cap the NVN image cache at 3 GiB), and fewer sparse upload stalls.
- Xenoblade Chronicles 2 now runs a frame ahead by default (about 41 to 60 FPS in the recorded
  Torigoth test). NVN rendering fixes landed for Xenoblade Chronicles 2 and Elden Ring, covering
  per-bank handle tables, compute handles and cubemap faces, strided handle arrays and geometry
  after isolines.
- Xenoblade Chronicles 3 Switch 2 Edition uses FSR 3.1 or NVIDIA DLSS in place of its DLSS
  network, and its NUP archive opens using the `romfs` folder beside its ExeFS. Elden Ring grace
  lights render through BMSK clamp lowering and its cloth copy order is fixed.
- Mario Kart 8 Deluxe Switch 2 Edition no longer stalls at boot waiting for font data
  (`nx2:pl:font` `GetFontDataSet`). Kirby and the Forgotten Land Switch 2 Edition boots past its
  font, eShop applet and `.nup` control-data checks (`pl:u` `GetBuiltInFontDataSet` 2020, closed
  eShop page applet result, loader NACP fallback).
- Switch 2 built-in font descriptors now return each font's offset and size in the fields the
  SDK reads, so titles load the standard, extension and language fonts correctly. Controller
  button icons are merged into the standard font, fixing missing system and controller icons
  such as Kirby Air Riders' GameShare prompt.
- NUP extraction verifies each member's SHA-256 while writing and removes partial output on a
  mismatch; localized `en-us` NUP titles are preferred over the default title.
- Corrupt NSO modules that fail to decompress are rejected with a visible error instead of
  looping forever, and segment SHA-256 mismatches are logged as warnings.
- Home Menu: the `-qlaunch`, `-hlaunch` and `-setup` shortcuts now open instead of being split
  into short options, and the long forms (`--qlaunch`, `--hlaunch`, `--setup`) are accepted.
  `ns` command stubs 3250/3251/3254 cover qlaunch on 23.x firmware.
- New **Start in Home Menu** general setting boots the firmware Home Menu fullscreen on startup,
  falling back to the game list when firmware or keys are missing.
- New **Switch 2 render target** option offers 720p, 1080p, 1440p and 4K (2160p) presets for
  Vulkan VTX-HLE, scaling eligible raster targets relative to the console's docked 1440p or
  handheld 1080p image while preserving dynamic-resolution proportions. Targets that cannot be
  recovered exactly stay at guest size, and existing resolution multipliers carry over.

### Audio, input, and services

- Switch 2 audio output pre-fills up to four 5 ms chunks and covers brief underruns with a
  bounded 30 ms fade and recovery instead of crackling; concealment stays outside guest playback
  accounting.
- Audio manager lifetime and registration fixes keep in/out managers alive for their sessions,
  service every registered output manager, register by owner under the manager lock and stop
  `aud:u` from creating unlinked managers. Games that open audio through `aud:u`, including Elden
  Ring, now get buffers released and play sound; renderer session IDs are no longer leaked when
  a null process handle is rejected.
- The Opus decoder keeps its state on the host and reports fixed work-buffer sizes.
- Single Joy-Cons stay independent when assigned to separate players, stalled HID streams
  recover without restarting the game, and an opt-in right Joy-Con keepalive is available through
  `EGLANTINE_RIGHT_JOYCON_KEEPALIVE_PORT`.
- The desktop app watches for a `reload-controls` request file and applies changed player
  controls to running controllers without reconnecting unchanged devices.
- Reworked the HD Rumble settings: regular and HD rumble are selected with a radio control
  instead of tabs, the dialog shows supported hardware and warns when no compatible controller
  is open, and Reset is available. Fixed RenHDrum packaging and rumble-mode restoration on
  Cancel.

### UI and frontends

- Tree, Grid and Carousel views share one grouped library, so switching views no longer rescans
  game directories. Library transitions animate, searches do not restart transitions on every
  keystroke, resizing avoids needless background work, and refreshes fade and sort games into
  place while the carousel returns to its previously centered game.
- Game list polish: carousel icons can be sized up to 512 pixels, grid highlights and titles wrap
  around the artwork, list-view thumbnails fill the card height, artwork edit buttons appear only
  on hover, the home background repaints correctly, and menu mnemonics are fixed.
- Fullscreen and windowing: Windows now uses native fullscreen on the game's monitor and covers
  its taskbar; **View → Fill Display in Fullscreen** is off by default, preserving the configured
  aspect ratio, and the status bar toggle works in fullscreen. Normal game windows fit the
  display's available area, and **View → Reset Window Size** offers 720p, 900p, 1080p, 1440p and
  4K presets.
- Configuration UI: the Per-Game configuration has a scroll area and remembers its window size,
  each configuration category remembers its selected tab, the anti-aliasing indicator is fixed,
  and applying settings that need a game or emulator restart offers restart now or later (with
  confirmation before stopping a running game and no prompt when changes are reverted).
- Platform fixes: Lucide icons ship as PNGs so static Qt builds show icons, outdated Eden
  references and links are removed, the log file is now `eglantine_log.txt`, Wayland stays the
  default on the Linux backend prompt, and Android system language mappings are corrected.
- Discord Rich Presence now shows the Eglantine build version in both game and idle statuses,
  alongside the logo tooltip.
- Closing the window no longer hangs when the emulation thread misses a stop: the frontend asks
  the CPU timing and GPU loops to stop cooperatively, waits on the worker's own event instead of
  `QThread::terminate()`, and exits after a bounded wait if the worker is stuck (#1005).

### Settings and presets

- Added **Enable save states (experimental)** under Settings → System → Core, off by default.
- Added **JIT code cache size per core** under Performance → RAM → Cache with Minimum (128 MiB),
  Default (512 MiB), RAM Altman (1,024 MiB) and Custom (32–1,024 MiB) choices, a live per-process
  budget estimate, and `EDEN_JIT_CODE_CACHE_MB` as a launch override; hosts with a fixed 128 MiB
  cache omit the control.
- Added CPU backend selection for ScarletNX (Experimental) in builds where it is enabled, plus
  **Start in Home Menu** and **Enable JIT Compile Diagnostics** debug options.
- Added a Kirby Air Riders game preset (VTX-HLE, Vulkan, docked, ScaleForce, FXAA and related
  settings) and switched the Ocarina of Time preset to Mailbox VSync.
- Settings metadata now records whether a change needs a game or emulator restart, driving the
  restart prompts in both global and per-game configuration dialogs.

### Reliability and diagnostics

- Kernel and memory lifetime fixes keep NVN-bound application memory until the runtime releases
  it, free finalized process memory and per-core main/idle threads and fiber references, reject
  wrapping addresses in 64-bit `WaitIfEqual`, and fix `MultiLevelPageTable::ReserveRange`,
  empty `VectorVfsFile` copies and zero-length `ScratchBuffer` copies.
- Video decoder teardown now completes release fences and stops readiness signals, and service
  workers are started serially and joined before leaving the service loop.
- Save-state hardening across kernel waits, page tables, GPU/GSV blobs, service sessions, audio
  timing, NVN records and frontend requests covers the validation and restore-race fixes from
  review.
- The live debug server has near-parity for VTX-HLE: capture manifests, raw guest presents, pass,
  sampled and dispatch artifacts, source-aware buffers, draw arguments, launches and native keys,
  GPU memory reads with resolution and flush, hidden-window screenshots, and ticket/service-time
  routing. Live NVN diagnostics add debug switches, submit hashes and strict-FP knobs.
- Added `EDEN_NX2_GPU_PASS_TIMING=1` for per-pass GPU timing summaries, CPU timing columns in
  `EDEN_NX2_FRAME_STATS` CSVs (pipeline selection, descriptors, pass preparation, mirror
  write-back, encode waits and inline encodes), and JIT cache-flush/compile counters in frame
  spikes and JIT compile diagnostics.
- Fixed macOS pipeline cache exception crashes, 16 KiB page fallback and OpenSSL linking; fixed
  GCC, CMake, OpenSSL and Windows shadow build warnings and cross-platform CI build failures.
- Added an isolated offscreen `qt-ui-tests` target, a shared Vulkan fixture and expanded NVN
  tests for GPU/HLE conversions, sampler anisotropy, sparse writes, upscale, frame generation and
  DLSS fallbacks, plus user and developer docs for save states, environment variables,
  deterministic mode, NVN verification and Qt UI verification.

### Builds and CI

- Added CodeQL C/C++ scanning, gitleaks secret scanning, an ASan/UBSan and TSan test workflow, a
  Dynarmic unit test workflow, and stronger pull request template checks (required boxes,
  regression tests, summaries and testing notes).
- Windows CI builds the MSVC job with `clang-cl`; tester builds use `clang-cl` with a `cl.exe`
  fallback for older commits, offer Visual Studio's Clang tools to existing installs, install
  prerequisites without winget when needed, and verify the full tool digest on reuse.
- Daily builds include ScarletNX on Windows and Linux, RenHDrum is pinned on every platform with
  a Linux Rust toolchain and absolute install path, macOS daily builds link OpenSSL correctly,
  and Android CI avoids Maven Central rate limits.
- Daily build caches are written in the default branch scope, `NIGHTLY_BUILD` is no longer a
  global compile definition, PR caches are restore-only with mold and ccache stats, and release
  publishing stops duplicating the one-release legacy asset names.
- Removed legacy code comments across the tree and enforced ADR 0001 with `comment-lint` in CI
  and the tracked pre-commit hook; updated documentation policy and Switchbrew/libnx attribution
  references.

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
