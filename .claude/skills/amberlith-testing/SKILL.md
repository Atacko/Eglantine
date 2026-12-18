---
name: amberlith-testing
description: "Run the Amberlith hardware-probe suite against Eglantine and read its scores: graphics family on the emulated GPU (amberlith.nro), NVN on VTX-HLE (Switch 2 ExeFS). Use for Amberlith scores, baselines, accuracy checks after a GPU change, failing Amberlith cases, or when a user reports bad results from a manual Amberlith run."
---

# Amberlith testing

Amberlith (`scarletnx/amberlith`) is a homebrew suite of hardware probes. Each case
writes a JSON line with `pass`, `fail`, `skip` or `crash`. Eglantine runs two of its
builds:

| Build | Path it tests | Setting | Mode words |
|---|---|---|---|
| `amberlith.nro` | emulated GPU (Maxwell/Ampere lowering, texture cache, engines) | `graphics_path=1` | `quick graphics notime noprogress` |
| `ounce/exefs/main` (Switch 2 ExeFS) | VTX-HLE (`src/core/hle/nvn/`, `src/video_core/nvn/`) | `graphics_path=0` | `quick nvn notime noprogress` |

The user ranks the graphics family first and NVN second.

## Linux and Windows

Both scripts are plain Python 3 and run on Linux and Windows. Call them with
`python3` on Linux and `py -3` on Windows (PowerShell or cmd). They also need `gh`,
logged in. Paths below use `<cache>`:

| | Linux | Windows |
|---|---|---|
| `<cache>` | `~/.cache/eglantine-amberlith` (`$XDG_CACHE_HOME` if set) | `%LOCALAPPDATA%\eglantine-amberlith` |
| emulator | `build/bin/eden-cli` | `build\bin\eden-cli.exe` |
| settings template | `~/.config/eglantine/sdl2-config.ini` | `%APPDATA%\eglantine\config\sdl2-config.ini` |
| isolation | XDG folders under `--out` | a portable copy of `eden-cli.exe` and its DLLs in `OUT\bin`, with `OUT\bin\user` |
| memory cap | systemd user scope, `MemoryMax`, no swap | job object, job memory limit (committed memory) |
| lock | `flock` in `$XDG_RUNTIME_DIR` | `msvcrt` lock in `%TEMP%` |

On both platforms, the run is also stopped when free memory falls below `--min-free`
(default 4 GiB). This is the backstop on Windows, where shared memory sections may not count
against the job limit. Run the emulator once by hand first so the settings template
exists. Windows builds ignore the XDG variables, so the script uses the portable `user`
folder instead.

## Get the builds

Use upstream nightlies. Do not build Amberlith locally: devkitPro is not installed,
and Amberlith's CI builds every commit on `main`. If a tool is missing, ask the user;
never search the whole disk for it.

```sh
python3 .claude/skills/amberlith-testing/scripts/fetch-nightly.py          # newest nightly
python3 .claude/skills/amberlith-testing/scripts/fetch-nightly.py --tag nightly-<date>-<sha>
```

On Windows: `py -3 .claude\skills\amberlith-testing\scripts\fetch-nightly.py`.
It checks the SHA-256 sums, unpacks into `<cache>/builds/<sha>/`, and prints the
`nro` and `ounce` paths to pass to the runner. Every score belongs to one Amberlith commit:
record the `<sha>` with each number, and take new baselines when the nightly
changes before you compare anything.

## Run

```sh
python3 .claude/skills/amberlith-testing/scripts/run-amberlith.py \
    --program ~/.cache/eglantine-amberlith/builds/<sha>/amberlith.nro \
    --mode "quick graphics notime noprogress" \
    --out ~/.cache/eglantine-amberlith/<date>/<sha>-high \
    --set gpu_accuracy=1 --set vulkan_device=0
```

```powershell
py -3 .claude\skills\amberlith-testing\scripts\run-amberlith.py `
    --program "$env:LOCALAPPDATA\eglantine-amberlith\builds\<sha>\amberlith.nro" `
    --mode "quick graphics notime noprogress" `
    --out "$env:LOCALAPPDATA\eglantine-amberlith\<date>\<sha>-high" `
    --set gpu_accuracy=1 --set vulkan_device=0
```

The script turns core dumps off on Linux and crash dialogs off on Windows, so a crash
ends the run instead of hanging it.

- `--set` takes the `sdl2-config.ini` key and the stored value; enums are numbers
  (`gpu_accuracy`: 0 Low, shown as Fast; 1 High. `astc_recompression`: 0 Uncompressed,
  1 BC1, 2 BC3).
- The script isolates the run: its own config, data and cache folders under `--out`,
  rewritten path keys, a hidden window. It stops at the report's summary and writes
  `OUT/summary.json` with counts and failed case names for each suite, plus `hit_memory_cap`.
- `skip=<suite>` in the mode words skips one suite, for example `skip=tex8k`. You cannot
  pick a single suite to run.
- `vulkan_device` is the index in `vulkaninfo --summary`. On Linux with RADV, add
  `--env MESA_VK_WSI_DEBUG=buffer`, or swapchain creation can fail on hybrid laptops
  and desktops.

## Memory: one emulator at a time

Two emulator runs at once froze a development PC twice. The runner enforces the rules on
both platforms: a machine-wide lock, at least `--min-available` GiB free before start
(default 14), a cap of `--memory-max` GiB (default 8), and a stop below `--min-free` GiB.
Never work around them:

- one emulator or one build at a time, never one beside the other;
- never raise `--memory-max` to make a run finish without a reason; a run that hits the cap is a
  finding, so report the case it died in. `hit_memory_cap` and `stopped_for_low_memory` in
  `summary.json` say why it ended. On Linux, `journalctl --user | grep oom-kill` confirms it;
- delegates run one at a time and use this script, never a bare `eden-cli`;
- never start or stop an emulator the user launched.

## Read the results

- **No output for about 160 s is normal.** The CPU reference step (judge: selfcheck,
  support, reference) runs before any GPU case.
- **A solid pink window under `noprogress` is expected.** The NVN window case presents
  magenta, and nothing presents after it.
- **Hidden runs never present a frame.** Anything gated on a presented frame (async
  pipeline budgets, frame pacing) behaves differently than in the user's Qt run. When the
  hidden and Qt results disagree, look for present-gated code first.
- **ASTC stays BC3 by default** because of VRAM limits. The exact-texel `astc` and
  `astcimage` cases and the `tex8k` ASTC cases fail under BC3, and that is expected. Never change the default
  to pass them. Check the decoder only in a test run with `--set astc_recompression=0`.
- **Test both accuracies.** Many game presets select Low, so a High-only score hides
  what players see.
- **Known gated cases on VTX-HLE:** the HMMA case needs `--env EDEN_NX2_TENSOR=1`,
  because tensor lowering is limited to listed program IDs. On AMD, task and mesh draws
  are dropped on both platforms because Eglantine turns `VK_EXT_mesh_shader` off on all
  AMD drivers.

## Separate emulator changes from test changes

When a score moves after both Eglantine and Amberlith changed, run the old Amberlith
build on the new Eglantine (and the reverse) before you blame either side. Keep the old
builds under `builds/<sha>/` for this.

## Amberlith is the reference, not the patient

Fix Eglantine, not the probe. A case that fails is a claim about hardware. If you think
the probe is wrong, tell the user and point to the upstream source. Do not
commit a local change to the Amberlith clone to make Eglantine pass: upstream rewrites
probes, and a local patch hides the Eglantine bug. Amberlith commits need its own
Change-Id and Signed-off-by rules, and pushing belongs to the user.

## Report

For each run give the Amberlith `<sha>`, the Eglantine commit, the OS, the GPU and driver, the settings
that differ from defaults, `passed/failed/skipped/crashed`, the peak memory, and the
failing suites with counts. Mark which failures are expected (BC3 ASTC, gated cases)
and which have issues. File new Eglantine bugs as GitHub issues.
