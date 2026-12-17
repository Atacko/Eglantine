# Platform, vendor, and capability gates

## Source paths

- Test target and registration: `src/tests/CMakeLists.txt`
- Test process cache isolation and environment: `src/tests/main.cpp`,
  `src/tests/common/test_shader_cache_isolation.cpp`
- NVN test sources and headless Vulkan helpers: `src/tests/nvn/*.cpp`,
  `src/tests/nvn/ampere_exec.h`
- Device/feature decisions used by tests and replay:
  `src/video_core/vulkan_common/vulkan_device.cpp`,
  `src/video_core/renderer_vulkan/nvn/nvn_features.h`,
  `src/common/settings.cpp` (`ResolveNvnHle`), `src/core/hle/nvn/config.h`
- Build/platform documentation: `docs/Build.mdx`, `docs/Development.mdx`,
  `docs/user/MacOS.mdx`, `docs/DriverBugs.mdx`, `docs/user/GpuTroubleshooting.mdx`,
  `docs/CI.mdx`
- Shared headless fixture: `src/tests/nvn/vulkan_fixture.h`,
  `src/tests/nvn/vulkan_fixture.cpp`
- Android Gradle settings: `src/android/app/build.gradle.kts`

## Behavior and risk

The Catch2 `tests` target compiles all NVN tests into one executable with
other Eglantine tests. Tests that use the shared fixture in
`src/tests/nvn/vulkan_fixture.*` create headless Vulkan instances, select a
device through `EDEN_TEST_VK_DEVICE` (index, device-name substring or
`vendor:0x...`), fail when an explicit selector matches nothing or when
`EDEN_TEST_REQUIRE_GPU=1` is set without a device, and otherwise call `SKIP`
when the device or a capability is missing. They print one stderr
`nvn-test-device` line and can write a JSON device report through
`EDEN_TEST_VK_REPORT`. Unmigrated helpers still select the first physical
device. Catch2 treats skips as successful test runs. Verification is therefore
only as strong as the recorded environment and skip log. The process creates a
private temporary shader cache, sets the Eden shader path to it, and clears
`EDEN_NX2_NVN_CACHE_DIR`; an explicitly supplied cache directory in a test is
honored.

Platform risk is concentrated in build toolchains and graphics APIs: Windows
release builds use Visual Studio LLVM's `clang-cl` against the MSVC ABI, not
MSVC cl; macOS uses MoltenVK with missing mesh-shader support; Android disables
the desktop tests target; and headless device selection depends on the Vulkan
loader and driver visibility.

## Tests, tags, and files

- `[nvn]` tests: `nvn-doctor.sh` prints the listed count, which includes hidden
  tests that also carry `[nvn]`. The feature files group them by ownership.
- Hidden tests: `[.compute-census]`, `[.coverage]`, `[.coverage-worker]`,
  `[.write-back-bench]`, `[.vram-stress]`, `[.mkw-filter-capture]`.
- Test target: `tests`; CTest registers one test named `tests`.
- Cache isolation test: `src/tests/common/test_shader_cache_isolation.cpp`
  tagged `[test-cache-isolation]`.
- Capability skip families across `src/tests/nvn/`:
  - Device presence: `SKIP("no Vulkan device")`.
  - Timestamps/query reset: `SKIP("the device cannot do timestamps or host query
    reset")`, `SKIP("no host query reset: occlusion queries span whole render
    passes")`, `SKIP("no host query reset: queries span passes and every report
    ends the pass")`.
  - Conditional rendering: `SKIP("VK_EXT_conditional_rendering is not
    available")`.
  - Pipeline library: `SKIP("no Vulkan device with
    VK_EXT_graphics_pipeline_library")`, `SKIP("no
    VK_EXT_graphics_pipeline_library with fast linking")`.
  - Vertex input dynamic state: `SKIP("no VK_EXT_vertex_input_dynamic_state")`.
  - Push descriptors: `SKIP("the device has no push descriptors")`.
  - Raw global and host import: `SKIP("raw-global memory is unsupported on this
    Vulkan device")`, `SKIP("raw-global storage mirroring requires
    host-imported guest pools")`, `SKIP("storage VRAM entries require
    host-imported guest pools")`, `SKIP("storage VRAM pool-size eligibility
    requires host-imported guest pools")`, `SKIP("split raw imports
    unavailable")`, `SKIP("device could not import split runs")`,
    `SKIP("raw global memory prerequisites unavailable")`.
  - Bindless table: `SKIP("no Vulkan device with bindless texture table")`.
  - Sparse: `SKIP("no sparse residency images")`, `SKIP("requires a sparse
    graphics queue")`, `SKIP("requires native BC6H sparse residency")`.
  - Alias/ASTC/BC: `SKIP("no alias transfer shader on this device")`,
    `SKIP("this exercises the decoded ASTC path")`, `SKIP("requires ASTC
    recompression with smart BC formats")`, `SKIP("requires desktop ASTC
    recompression")`, `SKIP("the device cannot run the GPU ASTC decoder")`,
    `SKIP("the device cannot run the GPU ASTC decoder and BC encoder")`,
    `SKIP("the device cannot run the BC7 encoder")`,
    `SKIP("the device cannot run the BC encoder into BC4/BC5")`,
    `SKIP("the device cannot run the BC encoder")`,
    `SKIP("the device has no native BC4 images to read the blocks of")`.
  - Data/process prerequisites: `SKIP("no shader store (run the coverage
    supervisor first)")`, `SKIP("started by the coverage supervisor only")`,
    `SKIP("the coverage supervisor needs Windows process APIs")`,
    `SKIP("EDEN_NVN_SHADER_DATA is not set")`,
    `SKIP("shader data root missing: ...")`,
    `SKIP("EDEN_TEST_BC_ENCODER_BASE_SPV is not set")`,
    `SKIP("set EDEN_NX2_TEST_FILTER_INPUT_RGBA and EDEN_NX2_TEST_FILTER_OUTPUT")`,
    `SKIP("names.txt not given (set EDEN_NVN_NAMES)")`.

## Runnable commands

```sh
ninja -C build -j"$(nproc)" tests
.claude/skills/verify-eglantine-nvn/scripts/nvn-doctor.sh
./build/bin/tests --list-tests "[nvn]"
./build/bin/tests --list-tags
./build/bin/tests "[nvn]"
./build/bin/tests "[test-cache-isolation]"
ctest --test-dir build --output-on-failure
```

List capability-gated tests before running:
`./build/bin/tests --list-tests "[nvn]" | grep -E "mesh|sparse|bindless|push|query|timestamp|ASTC|BC"`.

## Fixtures and prerequisites

- A configured test build (`BUILD_TESTING=ON`, `YUZU_TESTS=ON`).
- Desktop Vulkan loader and at least one physical device for GPU tests;
  headless instance creation must succeed.
- Device features/extensions listed above for the corresponding cases.
- Windows coverage supervisor: Windows process APIs and
  `EDEN_NVN_SHADER_DATA`; optional coverage environment variables.
- `EDEN_TEST_BC_ENCODER_BASE_SPV` for the optional BC encoder comparison.
- Optional `EDEN_NVN_NAMES` for the function-name table check.
- Optional filter input/output image variables for the filter capture test.

## OS and platform notes

- Linux x86_64/aarch64: desktop test target; headless Vulkan depends on loader
  and device. Record architecture explicitly.
- Windows x86_64: release builds use Visual Studio LLVM `clang-cl` per
  `docs/Build.mdx`; do not substitute MSVC and expect equivalent build
  assumptions. `_WIN32` branches exist in host import, raw-global fixtures,
  bridge tests, Vulkan probes, runtime and coverage supervisor. Coverage
  supervisor skips on non-Windows.
- macOS arm64: MoltenVK translates Vulkan to Metal, does not expose mesh
  shaders, and feature support varies by macOS/MoltenVK version and Apple
  chip. Expect mesh and other capability skips; do not present a macOS skip as
  a validation of fallback behavior unless the fallback case actually ran.
- Android arm64: `src/android/app/build.gradle.kts` passes `-DBUILD_TESTING=OFF`
  and `-DYUZU_TESTS=OFF`; there is no shipped desktop `tests` binary. Verify
  Android replay behavior with a desktop test build plus a bounded device app
  run, clearly separating the two.
- FreeBSD and other experimental targets: check `docs/Build.mdx`; no NVN test
  code assumes a particular Unix platform, but Vulkan support varies.

## GPU, vendor, and capability notes

| Capability/vendor | Tests affected | What to record |
| --- | --- | --- |
| NVIDIA proprietary / NVK | Sparse, sparse and fast GPL, query reset, BCn, timestamps, raw global | Device name, driver version, extension presence, skip lines |
| AMD proprietary / RADV | Conditional rendering, GPL, task/mesh strategy, sparse, BCn, fence/timing behavior | Device, driver, extension presence, skip lines |
| Intel proprietary / Mesa | Query reset, dynamic state, GPL, pipeline cache timing, sparse | Device, driver, extension presence, skip lines |
| Apple/MoltenVK | Messy capability subset: no `VK_EXT_mesh_shader`; host import, sparse, GPL, push descriptors vary | macOS/MoltenVK version, chip, skip lines |
| Software Vulkan | Most GPU tests either pass simple compute/draw or skip on extensions/features | Loader/device name, explicit skip list |
| Devices without native BCn/ASTC | Block-view and ASTC/BC encoder cases skip; CPU classifier/decode tests still run | Which native/encoder paths were skipped |

## Coverage status

| Item | Status | Detail |
| --- | --- | --- |
| Device selection | `gap` | partially done: shared fixture selects device index, case-insensitive `deviceName` substring or `vendor:0x...` through `EDEN_TEST_VK_DEVICE`; unmigrated GPU helpers still take `devices[0]` |
| Shared fixture | `gap` | partially done: migrated to `src/tests/nvn/vulkan_fixture.*` are `draw.cpp`, `indirect.cpp`, `vulkan.cpp`, `gpu_conversions.cpp`. Remaining helpers: `compute_vulkan.cpp`, `memory.cpp`, `pipeline_cache.cpp`, `astc_bc.cpp`, `gpu_profile.cpp`, `write_back.cpp`, `untile_gpu.cpp`, `astc_gpu.cpp`, `ampere_exec.h` |
| Skip accounting | `gap` | partially done: 232 `SKIP("no Vulkan device")` sites; migrated files honor `EDEN_TEST_REQUIRE_GPU=1` and can write `EDEN_TEST_VK_REPORT` plus the `nvn-test-device` stderr line; Catch2 still exits 0 on skips |
| Buffer device address in tests | `skipped` | `Vulkan::Device` enables `VK_KHR_buffer_device_address` only when `Settings::ResolveNvnHle().hle` is true. A plain `[nvn]` run leaves it off, so 16 GPU tests skip on every device (8 raw-global, 5 pool mirror, 2 storage VRAM pool-size, 1 split raw import). `EDEN_NX2_NVN_HLE=1 ./build/bin/tests "[nvn]"` runs them: on the RTX 4070 SUPER 3 fail, see the `broken` rows in `vulkan-memory-textures.md` and `pipelines-cache.md` |
| Default paths | `cpu-only` | `raw_global.cpp` finds `spirv-val` on `PATH` and warns when it is missing; `compute_census.cpp` uses `EDEN_NVN_RESULTS_DIR` (default: system temp); `types.cpp` reads only `EDEN_NVN_NAMES`. `shaders_coverage.cpp` keeps its Windows paths because its cleanup is guarded to them |
| Platform-only tests | `skipped` off their platform | `[.coverage]` needs Windows process APIs; Dynarmic scalar SVC tests in `bridge.cpp` are x86_64-only |

## Known gaps

- There is no committed per-vendor CI test report or machine-readable skip
  database. Feature files describe gates in source; actual status requires a
  recorded run.
- GPU tests in the unmigrated files still pick the first physical device; use
  `EDEN_TEST_VK_DEVICE` with the shared fixture (`draw.cpp`, `indirect.cpp`,
  `vulkan.cpp`, `gpu_conversions.cpp`) and record the device report.
- macOS/Android cannot be fully represented by desktop Catch2 runs; Android
  disables tests and macOS capability skips hide some paths.
- The hidden coverage/census tests depend on external shader data and Windows
  process APIs and are not part of the normal public test result.
- A passing tag run with many SKIP lines is weaker than it looks. Always count
  and report skipped cases.

## Evidence

Use `run-nvn-test.sh` to capture `command.txt`, `environment.txt`, `test.log`
and `exit-code` under `/tmp/eglantine-nvn-run/evidence` or another directory
outside the checkout. Use `run-nvn-all-devices.sh` to exercise every device
reported by `vulkaninfo --summary`, keeping one run directory and
`evidence/device-report.json` per device. Include the doctor output,
OS/architecture, compiler, configure options, GPU device/driver/API version,
tag expression, explicit hidden tags, and every SKIP line. Keep live game
checks bounded and separate from automated test evidence.
