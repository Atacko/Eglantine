---
name: verify-eglantine-nvn
description: "Verify Eglantine NVN HLE IPC, recorder, and Vulkan replay backends with targeted Catch2 tests, feature maps, skip accounting, platform notes, and evidence. Use when changing or triaging src/core/hle/nvn, src/video_core/nvn, src/video_core/renderer_vulkan/nvn, or src/tests/nvn."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Verify Eglantine NVN

Use this skill when a change or investigation touches NVN HLE, the NVN record
contract, the Vulkan NVN replay, emulated GPU lowering used by those tests, or
the tests under `src/tests/nvn/`. For Qt Widgets UI behavior use
`verify-eglantine` instead.

The NVN path is opt-in. `Settings::ResolveNvnHle` enables it when
`EDEN_NX2_NVN_HLE` is set to anything other than `0`, or when
`graphics_path` is `Hle` for a Switch 2 program. The default for Switch 2 is
the emulated GPU. The HLE is not active for Switch 1 programs. The code split
is:

- `src/core/hle/nvn/`: guest NVN API entry points, thunk encoding, bridge and
  SDK tables, runtime lifecycle, device and object state.
- `src/video_core/nvn/`: record contract, recorder, command stream, queue sync,
  sink gate, uniform snapshot, guest layouts and shared NVN types.
- `src/video_core/renderer_vulkan/nvn/`: Vulkan replay, draws, passes, compute,
  pipelines, textures, memory pools, sparse residency, present, debug and
  profiling. `src/video_core/renderer_vulkan/nvn/DESIGN.md` is the architecture
  record for this layer.
- `src/tests/nvn/`: Catch2 tests compiled into the `tests` target.

## Build

Reuse an existing configured test build when present:

```sh
ninja -C build -j"$(nproc)" tests
```

If the build directory is missing or tests are disabled, configure it:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DYUZU_TESTS=ON
ninja -C build -j"$(nproc)" tests
```

On Windows release builds use the Visual Studio LLVM component's `clang-cl`,
not MSVC, as described in `docs/Build.mdx`:

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl
cmake --build build --target tests --parallel
```

The configured test build in this checkout sets `BUILD_TESTING=ON` and
`YUZU_TESTS=ON`. Android Gradle builds pass `BUILD_TESTING=OFF` and
`YUZU_TESTS=OFF`, so the desktop `tests` target is not part of an Android
package.

## Run with NVN HLE device features

`Vulkan::Device` enables buffer device address and host memory import only
when NVN HLE resolves on. The shared fixture's `HeadlessVulkanOptions` lets a
test choose `nvn_hle`, `graphics_path` and `nvn_pipeline_library` without the
environment variable; the fixture saves and restores those settings and
`EDEN_NX2_NVN_HLE` around the device lifetime. Tests that need raw-global,
buffer device address or host import pass `.nvn_hle = true`, so a plain run
covers them; the GPL emulated-path test pins `.graphics_path = Emulated`.

Run both modes and report each:

```sh
./build/bin/tests "[nvn]"
EDEN_NX2_NVN_HLE=1 ./build/bin/tests "[nvn]"
```

## Linux and Windows

The helper `.claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py` is plain Python 3 and runs the same on
both. Call it with `python3` on Linux and `py -3` on Windows. Commands below use
Linux paths. On Windows the test binary is `build\bin\tests.exe`, `vulkaninfo`
comes with the Vulkan SDK or the GPU driver, and the default evidence folder is
`%TEMP%` instead of `/tmp`. `EDEN_TEST_VK_DEVICE` and the tag expressions are the
same. In PowerShell, set variables with `$env:EDEN_TEST_VK_DEVICE = "1"` and quote
tag expressions: `.\build\bin\tests.exe "[nvn][bridge]"`.

## Doctor

Run the read-only doctor before a verification run:

```sh
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py doctor
```

It reports the repository head, configure options, test binary presence,
Catch2 options, the number of tests matched by `[nvn]`, and Vulkan summary
lines when `vulkaninfo` is available. It does not launch an emulator or change
files. Pass `--run-dir DIR` or set `EGLANTINE_NVN_RUN_DIR` to print the planned
evidence directory.

## Run

Run all public NVN tests:

```sh
./build/bin/tests "[nvn]"
```

List tests or tags without running them:

```sh
./build/bin/tests --list-tests "[nvn]"
./build/bin/tests --list-tags
```

Run focused areas with Catch2 tag expressions:

```sh
./build/bin/tests "[bridge]"
./build/bin/tests "[nvn][state]"
./build/bin/tests "[nvn][dlss]"
./build/bin/tests "[nvn][compute]"
./build/bin/tests "[nvn][shaders]"
./build/bin/tests "[nvn][present]"
./build/bin/tests "[nvn][memory]"
./build/bin/tests "[nvn][sparse]"
./build/bin/tests "[nvn][pipeline-lookahead]"
./build/bin/tests "[nvn][recorder]"
./build/bin/tests "[nvn][mkw]"
```

Hidden tests have tags beginning with `.`. Catch2 only runs them when the tag
is named explicitly:

```sh
./build/bin/tests "[.compute-census]"
./build/bin/tests "[.coverage]"
./build/bin/tests "[.coverage-worker]"
./build/bin/tests "[.write-back-bench]"
./build/bin/tests "[.bc-encode-bench]"
```

Run a tag expression on every Vulkan device reported by `vulkaninfo --summary`:

```sh
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py all-devices "[nvn][pass_state]"
```

`all-devices` creates a separate run directory per `GPU<n>`, runs the `test`
command with `EDEN_TEST_VK_DEVICE=<n>` and `EDEN_TEST_VK_REPORT` set
to that run's `evidence/device-report.json`, writes a fallback report from
`vulkaninfo` when the fixture was not invoked, prints a per-device
status/skip summary, and exits non-zero if any device fails. Pass
`--run-dir DIR` to choose the parent directory; otherwise it uses a
new folder in the system temporary directory.

`ctest` registers the single `tests` executable, not per-tag tests:

```sh
ctest --test-dir build --output-on-failure
ctest --test-dir build -R '^tests$' --output-on-failure
```

Use the `test` command for a logged run in the system temporary directory:

```sh
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py test "[nvn][bridge]"
```

It writes `command.txt`, `environment.txt`, `test.log`, `exit-code` and
`skips.txt` under `$EGLANTINE_NVN_RUN_DIR/evidence` and returns the test exit
status. The test executable creates and removes its own private shader-cache
directory, ignores an inherited `EDEN_NX2_NVN_CACHE_DIR` while
`src/tests/main.cpp` owns the process, and uses existing tests' explicit cache
directories when those tests supply one. A killed test process can leave the
private temporary directory behind.

## Evidence

A useful proof records the command, git head, configure options, OS, compiler,
GPU device and driver, Vulkan API version, relevant enabled or missing
features, exit status, Catch2 pass/fail/skip summary, and the log. Record SKIP
results separately. A skipped GPU test is not verified coverage.

All GPU-backed NVN tests use the shared fixture, honor `EDEN_TEST_VK_DEVICE`,
and fail on an explicit selector that matches no device. A machine can
therefore have a Vulkan device and still skip a test when a capability is
absent, for example mesh shaders, host query reset, push descriptors,
conditional rendering, graphics pipeline library, vertex input dynamic state,
external memory host, buffer device address, 64-bit shader integers, sparse
residency, native BC formats, ASTC/BC GPU encoders, or a bindless texture
table. `tests` returns success for skipped tests. Read the summary line and
per-test SKIP text before claiming a feature passed.

Evidence belongs outside the repository, by default under the system temporary
directory (`/tmp` on Linux, `%TEMP%` on Windows). Do not write logs, dumps or shader caches
into the checkout. Do not start or stop an emulator the user launched. If a
live game check is required, use the bounded `nx2-lab-automation` workflow
with `tools/nx2/lab_ctl.py` and stop only the instance started for the run.

## Local hardware is the reference

Verification runs on the developer's machine, on its OS, against every Vulkan
device that machine exposes. There is no hosted GPU runner. A machine with an
NVIDIA card and an AMD iGPU must run the GPU tags on both; one device passing
says nothing about the other. Linux is the primary platform; a developer on
Windows (Visual Studio LLVM `clang-cl`) or macOS (MoltenVK) runs the same
skill there and records the result the same way.

The shared headless Vulkan fixture in `src/tests/nvn/vulkan_fixture.*`
selects the device through environment variables:

- `EDEN_TEST_VK_DEVICE`: unset selects index 0. A decimal index (for example
  `1`), a case-insensitive `deviceName` substring (`radv`, `nvidia`), or
  `vendor:0x10de` / `vendor:0x1002` selects a matching device. An explicit
  selector that matches no device fails the test instead of skipping it.
- `EDEN_TEST_REQUIRE_GPU=1`: turns a missing Vulkan device into a test failure
  instead of `SKIP`.
- `EDEN_TEST_VK_REPORT`: path of a JSON report written once per process when
  the fixture first creates a device. It contains `deviceName`, `vendorID`,
  `deviceID`, `driverName`, `driverInfo`, `apiVersion`, `driverVersion` and
  `enabledDeviceExtensions`. Nothing is written when the variable is unset.
  The fixture also prints one stderr line:
  `nvn-test-device: <name> (<driverName> <driverInfo>)`.

Every NVN GPU test file uses the shared fixture; only
`src/tests/nvn/vulkan_fixture.cpp` enumerates physical devices or indexes
`devices[0]`. `HeadlessVulkanOptions` carries the per-test device options
(`nvn_hle`, `graphics_path`, `nvn_pipeline_library`).

| Platform | Notes |
| --- | --- |
| Linux x86_64 | Primary. Build `tests` with `BUILD_TESTING=ON` and `YUZU_TESTS=ON` |
| Linux aarch64 | Same target and gates; no NVN test branch depends on the architecture |
| Windows x86_64 | Build with `clang-cl`. Some tests default to Windows-only paths (see `features/platform-capabilities.md`) |
| macOS arm64 | MoltenVK has no `VK_EXT_mesh_shader`; mesh paths take the compute fallback or skip |
| Android arm64 | Gradle sets `BUILD_TESTING=OFF`; verify on a desktop build |

GPU and vendor notes:

| Vendor or device class | What to expect and check |
| --- | --- |
| NVIDIA proprietary (Windows/Linux) | Reference path for many timelines and sparse features; still verify each capability gate and record driver version |
| NVIDIA NVK | Vulkan implementation follows device-reported features; do not assume proprietary-driver behavior |
| AMD proprietary and RADV | Features vary by driver and generation; task/mesh shader strategy and fence waiting have user-visible workarounds documented elsewhere; tests still use device capabilities |
| Intel proprietary Windows and Mesa | Device features and pipeline cache behavior vary by driver; pipeline disk-cache tests and shutdown ordering matter |
| Apple/Metal through MoltenVK | Missing `VK_EXT_mesh_shader`; pipeline library, dynamic state, push descriptors, host import and sparse support depend on the version and device |
| Software Vulkan (lavapipe/SwiftShader) | Useful for CPU-only smoke runs when it exposes the required extensions; many GPU-heavy, sparse, BC/ASTC encoder and hardware-format tests skip or fail capability checks |
| Sparse-capable hardware | Sparse tests require sparse residency images and may require a sparse graphics queue or native BC6H sparse residency |
| Device without native BCn | Some block-view tests skip when native BC4 images or BCn encoders are unavailable |

Settings and environment variables that change what is exercised:

- `EDEN_NX2_NVN_HLE`: overrides `graphics_path`; any value except `0` enables HLE.
  The shared fixture saves, clears and restores it for tests that pass an
  explicit `nvn_hle` or `graphics_path` option.
- `graphics_path`: default `Emulated`; `Hle` selects VTX-HLE for Switch 2 programs.
- `EDEN_NX2_NVN_UBO_SNAPSHOT`, `EDEN_NX2_TRY_BARRIER_MERGE`,
  `EDEN_NX2_TRY_DISPATCH_ORDER`, `EDEN_NX2_NVN_GPU_PROFILE`,
  `EDEN_NX2_NVN_TS_OFFSET`, `EDEN_NX2_NVN_CACHE_DIR`,
  `EDEN_NX2_NVN_COSTSPLIT`, `EDEN_NX2_NVN_ASTC_STANDIN`: diagnostic or
  candidate paths exercised by specific tests. Read the test file before
  relying on one.
- Coverage supervisor variables such as `EDEN_NVN_SHADER_DATA`,
  `EDEN_NVN_COVERAGE_WORKDIR`, `EDEN_NVN_COVERAGE_JOBS` and
  `EDEN_NVN_COVERAGE_LIMIT`: hidden `[.coverage]` tests only.
- `EDEN_TEST_BC_ENCODER_BASE_SPV`: one BC encoder test skips unless set.
- `EDEN_NVN_SPIRV_VAL`: `spirv-val` used by `raw_global.cpp`; defaults to the
  one on `PATH`, `none` disables validation. A missing tool prints a warning.
- `EDEN_NVN_RESULTS_DIR`: input and output root for `[.compute-census]`;
  defaults to `eglantine-nvn-results` under the system temp directory.
- `EDEN_TEST_VK_DEVICE`, `EDEN_TEST_REQUIRE_GPU`, `EDEN_TEST_VK_REPORT`:
  device selection, required-GPU failure and device report for the shared
  headless Vulkan fixture; see "Local hardware is the reference".
- `EDEN_NVN_NAMES`: `NVN function table matches names.txt` skips when the
  names file is absent.

## Keep the map current

The feature map lives in `features/README.md`. Each feature file records source
paths, behavior and risk, tests and tags, runnable commands, prerequisites,
platform notes, GPU capability notes, a coverage status table, known gaps and
evidence. Status values are defined in `features/README.md`.

When you add, rename or delete a test under `src/tests/nvn/`:

1. Confirm the test is compiled by `src/tests/CMakeLists.txt` and run it
   directly.
2. Update the owning feature file's test list, tags and runnable command, and
   move its coverage row to the status the run proved, naming the device.
3. If the test introduces a capability skip or environment variable, update the
   prerequisites and GPU notes in the feature file, `platform-capabilities.md`
   and the platform table above when it affects a platform or vendor.
4. Re-run `python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py doctor` and the
   focused tag command, then update the developer page
   `docs/developer/nvn-verification.mdx` if commands, paths or status changed.
5. Run `python3 -I tools/comment-lint.py --check` and `git diff --check`.

When you change a production path, find its feature file from the source paths
table in `features/README.md` and run that file's command plus the nearest
neighboring tag. Update the risk and known-gaps sections only with behavior you
have actually checked.

## Helpers

One helper for Linux and Windows, `.claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py`:

```sh
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py doctor [--run-dir DIR]
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py test [--run-dir DIR] <tag-expression> [Catch2 args...]
python3 .claude/skills/verify-eglantine-nvn/scripts/nvn-verify.py all-devices [--run-dir DIR] <tag-expression> [Catch2 args...]
```

`doctor` is read-only. `test` uses `--run-dir`, else `$EGLANTINE_NVN_RUN_DIR`,
else a new temporary folder. It records the environment and command, copies
output to `evidence/test.log`, writes `evidence/exit-code` and
`evidence/skips.txt`, and keeps the evidence for review. `all-devices` runs `test`
once per `GPU<n>` from `vulkaninfo --summary` with `EDEN_TEST_VK_DEVICE=<n>` and a
per-device `evidence/device-report.json`, then prints each device's status and
skip count. The helper never starts or stops an emulator process.

Amberlith runs (graphics on the emulated GPU, NVN on VTX-HLE) use the
`amberlith-testing` skill and its `run-amberlith.py`, which holds the
memory rules for every emulator run.
