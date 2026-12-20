# Compute and NVN shader lowering

## Source paths

- Compute replay: `src/video_core/renderer_vulkan/nvn/nvn_compute.cpp`,
  `nvn_draw_shadow.cpp`, `nvn_upload.cpp`, `nvn_context.cpp`,
  `nvn_pass_state.h`
- Compute driver bank and shader layout:
  `src/video_core/nvn/shader/nvn_compute_bank.cpp`, `nvn_compute_bank.h`,
  `nvn_descriptor_layout.cpp`, `nvn_descriptor_layout.h`,
  `nvn_driver_layout.h`, `nvn_handle_program.h`, `nvn_program_map.cpp`,
  `nvn_program_map.h`
- Shader translation and lowering entry points used by replay:
  `src/video_core/renderer_vulkan/nvn/nvn_pipeline_cache.cpp`,
  `nvn_pipeline_vk.cpp`, `nvn_vertex_stage*.h`,
  `src/video_core/nvn/shader/*`,
  `src/video_core/host_shaders/nvn_*.comp` where referenced by the tests
- Raw global memory: address-table and shader translation paths referenced by
  `src/tests/nvn/raw_global.cpp` and `src/tests/nvn/compute_vulkan.cpp`,
  including `src/video_core/buffer_cache/raw_global_table.h`
- Ampere execution harness: tests and helpers under `src/tests/nvn/`
  (`ampere_exec.*`, `ampere_direct_exec.cpp`) plus the video core Ampere
  lowering code they exercise

## Behavior and risk

The compute path translates NVN compute controls, descriptor banks, storage
buffers and images, push constants, synthetic handles and raw global memory
into Vulkan compute pipelines and dispatches. It shares storage shadows, pool
mirrors, write-back and barrier logic with graphics. Risk is in wrong control
offsets, driver-bank table classification, handle rebasing, descriptor layout
identity, storage/image lifetime and synchronization, raw-global address
resolution, dispatch ordering around game barriers and compute pipeline
replacement during shader refresh. A lowering bug can produce valid SPIR-V
with wrong arithmetic, memory or binding mapping.

## Tests, tags, and files

- `[nvn][compute]`, `[nvn][shaders]` and `[nvn][shader-refresh]` cover separate
  texture and sampler table placement, samplerless reads and cache identity.
- `src/tests/nvn/compute.cpp`: `[nvn][compute]` compute window and driver bank
  layout, legacy window equivalence, colliding storage slots.
- `src/tests/nvn/compute_legacy.cpp`: `[nvn][compute]` legacy dynamic bank
  behavior.
- `src/tests/nvn/compute_vulkan.cpp`: `[nvn][compute]` and `[nvn]`, plus
  focused tags such as `[alias]`, `[attachment-load]`, `[inline]`, `[mirror]`,
  `[mirror-owned]`, `[mkw]`, `[mkw-vram]`, `[overlap]`, `[pipeline-lookahead]`,
  `[raw]`, `[raw-table-rebuild]`, `[rescale]`, `[shader-refresh]`,
  `[uniform-snapshot]`. Covers
  dispatch, indirect dispatch, push constants, driver-bank header, async
  pipeline wait, storage shadows, VRAM/mirror/raw aliases, render conditions,
  timestamps/occlusion, bindless cases, draw state and compute raw-global
  demand promotion.
- `src/tests/nvn/compute_census.cpp`: hidden `[.compute-census]`; skips without
  a shader store (`SKIP("no shader store (run the coverage supervisor first)")`)
  and uses `EDEN_NX2_NVN_CENSUS`/`EDEN_NVN_CENSUS_*` variables.
- `src/tests/nvn/ampere_exec.cpp`: `[nvn][ampere_exec]` plus `[tld4]`, `[i2f]`,
  `[f2i]`, `[f2ip]`; GPU arithmetic/lowering checks, skip without Vulkan
  device.
- `src/tests/nvn/ampere_direct_exec.cpp`: `[nvn][ampere_direct_exec]` plus
  `[amberlith]`, `[uprmt]`; direct Ampere instruction and arithmetic checks,
  skip without Vulkan device.
- `src/tests/nvn/shaders.cpp` with `[nvn][tessellation]` checks evaluation
  domain, spacing, winding, invalid controls and conditional texture handle
  reuse on the CPU.
- `src/tests/nvn/shaders.cpp`: `[nvn][shaders]` control section parsing,
  compute local memory, handle word classification/rebasing, storage slots,
  preparation, wave mask, synthetic handles, descriptors, base instance,
  unsupported handle words, handle programs, SPIR-V binding numbering, compute
  layout, uniform-buffer ambiguity, last handle key, task/mesh controls and
  driver bank tables.
- `src/tests/nvn/shaders_position.cpp`: `[nvn][shaders][mesh]` mesh program
  output topology.
- `src/tests/nvn/raw_global.cpp`: `[nvn][shaders]` and `[nvn]`
  (`[raw_coverage]`) address classification, PhysicalStorageBuffer64 emission,
  address range table and missed-address coverage.
- `src/tests/nvn/shaders_containers.cpp`: `[nvn]` SHA-256, control builder,
  BNSH, SARC, zstd, BAHS, NDSR, sead, NSO, damaged/truncated input and
  `ScanFile`/`ScanRoot`. `nvn_shader_containers.cpp` is a helper, not a test
  case file.
- `src/tests/nvn/shaders_coverage.cpp`: hidden `[.coverage]` and
  `[.coverage-worker]`; requires shader data (`EDEN_NVN_SHADER_DATA`), worker
  coordination and Windows process APIs for the supervisor.

## Runnable commands

```sh
ninja -C build -j"$(nproc)" tests
./build/bin/tests "[nvn][tessellation]"
./build/bin/tests "[nvn][compute]"
./build/bin/tests "[nvn][shaders]"
./build/bin/tests "[nvn][mesh]"
./build/bin/tests "[nvn][ampere_exec]"
./build/bin/tests "[nvn][ampere_direct_exec]"
./build/bin/tests "[nvn][raw-table-rebuild]"
./build/bin/tests "[nvn]"
./build/bin/tests "[.compute-census]"
./build/bin/tests "[.coverage]"
./build/bin/tests "[.coverage-worker]"
```

`AGENTS.md` also names the broader lowering suite `./build/bin/tests "[ampere]"`.
Use it when the change touches shared Ampere lowering outside `src/tests/nvn/`;
record which tag actually ran.

## Fixtures and prerequisites

Compute control parsing, handle classification, container parsing, shader
layout, raw-global tables and some driver-bank tests run without a GPU. GPU
compute and Ampere cases skip with `SKIP("no Vulkan device")`. Additional
prerequisites seen in `compute_vulkan.cpp`:

- Host query reset (`no host query reset: queries span passes and every report
  ends the pass`).
- Conditional render extension (`VK_EXT_conditional_rendering is not
  available`).
- Raw-global support and host-imported pools (`raw-global memory is
  unsupported on this Vulkan device`, `raw-global storage mirroring requires
  host-imported guest pools`, `storage VRAM entries require host-imported
  guest pools`, `split raw imports unavailable`, `device could not import split
  runs`, `raw global memory prerequisites unavailable`).
- Bindless texture table (`no Vulkan device with bindless texture table`).
- ASTC recompression/BC formats for smart BC and desktop ASTC cases
  (`requires ASTC recompression with smart BC formats`, `requires desktop ASTC
  recompression`).
- Coverage supervisor: Windows process APIs, `EDEN_NVN_SHADER_DATA`, optional
  `EDEN_NVN_COVERAGE_WORKDIR`, `EDEN_NVN_COVERAGE_JOBS`,
  `EDEN_NVN_COVERAGE_LIMIT`, `EDEN_NVN_KEEP_SPV`, `EDEN_NVN_SPIRV_VAL` and
  shader report suffixes. `compute_census` requires the coverage shader store
  first.

## OS and platform notes

Coverage supervisor tests skip on non-Windows with
`SKIP("the coverage supervisor needs Windows process APIs")` and require the
external shader data path. Other shader and compute tests are platform-neutral
C++ with headless Vulkan. macOS/MoltenVK lacks mesh shader support, so mesh
paths use fallback or skip; task/mesh shader control parsing still runs on CPU.
Windows release builds use `clang-cl` per `docs/Build.mdx`. Android app builds
do not build the desktop test binary.

## GPU, vendor, and capability notes

- GPU compute/Ampere cases require a working Vulkan compute queue; the shared
  fixture selects the device through `EDEN_TEST_VK_DEVICE`.
- Raw-global and storage-mirror cases need buffer device address, 64-bit shader
  integers and in some cases host memory import; software Vulkan and MoltenVK
  may skip.
- Query reset and conditional rendering gate report/condition cases.
- Bindless texture table tests skip when the device/runtime does not support
  the table path.
- ASTC/BC smart cases depend on native/encoder support and can skip while CPU
  classifier tests run.
- Ampere tests compare lowered arithmetic on GPU; skipping those leaves only
  CPU control/classification coverage.

## Coverage status

| Item | Status | Detail |
| --- | --- | --- |
| Evaluation control section and conditional handle selection | `verified` | CPU only |
| Compute replay, lowering, Ampere execution | `verified` on RTX 4070 SUPER and RADV RAPHAEL_MENDOCINO; `skipped` without mesh/task, subgroup size control or bindless limits | All GPU compute tests use the shared fixture; raw-global, BDA and host-import cases opt into `.nvn_hle = true` and run in a plain `[nvn]` invocation; split raw imports skip on RADV (host import unavailable) |
| SPIR-V validation in `raw_global.cpp` | `verified` when `spirv-val` is on `PATH` | Finds `spirv-val` on `PATH`, or uses `EDEN_NVN_SPIRV_VAL` (`none` disables). Without it the test prints a Catch2 warning instead of validating |
| `[.compute-census]` | `skipped` | Needs an external shader store under `EDEN_NVN_RESULTS_DIR/work` (default: the system temp directory) |
| `[.coverage]` | `skipped` off Windows | The supervisor uses Windows process APIs and deletes only under `C:/eg/results/nvn` or `F:/eg/results/` |
| Amberlith (`ounce`, `[amberlith]`) | `verified` on NVIDIA GeForce RTX 4070 SUPER (NVIDIA 620.85.02) for VTX-HLE `ounce` and `[amberlith]`; `broken` on RADV RAPHAEL_MENDOCINO (Mesa 26.3.2) for VTX-HLE `ounce`: 89/100 (922 pass / 11 fail, every task/mesh draw rejected because `VK_EXT_mesh_shader` is off on AMD, #1076), and only with `MESA_VK_WSI_DEBUG=buffer`, without which swapchain creation fails and `eden-cli` crashes (#1075); `[amberlith]` `verified` on RADV | Amberlith `d34caaf` stock and `c16fad8` with the apart probe fix: Ounce `quick nvn notime noprogress` on VTX-HLE default 96/100 (HMMA + 3 apart fail; 929 pass / 4 fail), `EDEN_NX2_TENSOR=1` 97/100 (930 pass / 3 fail), fixed probe `EDEN_NX2_TENSOR=1` + `VK_LAYER_KHRONOS_validation` 100/100 (933 pass / 0 fail, zero validation errors). `[amberlith]` 2 tests / 387 assertions pass on both GPUs; `[ampere_direct_exec]` 856 assertions / 13 tests pass on both. NRO emulated-GPU Accurate graphics catalogue on NVIDIA (async shaders off, ASTC uncompressed, DMA Safe, sync memory ops, reactive flushing off, buffer history on, GPL/unswizzle on): 868 cases, 854 pass / 14 fail (all `coverage`: sample masks #1073, modulation #1074), zero new or changed cases against the 2026-12-01 baseline; with only `gpu_accuracy=1` on fresh defaults (async shaders on, ASTC BC3) the same run fails 121. The judge CPU reference step (~160 s, wimsy `CheckCrowd` ~60 s) precedes the nvn cases (~3 min per run). |

## Known gaps

- `[.compute-census]` and `[.coverage]` are hidden and data-dependent; they are
  not part of the normal `[nvn]` result and can skip without external shader
  store or Windows process support.
- Vendor-specific behavior requires an explicit `EDEN_TEST_VK_DEVICE` run; a
  pass on one device does not cover another.
- `raw_global.cpp` and `compute_vulkan.cpp` include optional diagnostic
  environment paths that are not all covered by default test runs.
- A successful lowering test does not guarantee visual correctness in a title;
  pair visual claims with a bounded game run.

## Evidence

Record the focused tag command, test names, Catch2 summary and every SKIP line.
For GPU compute or Ampere changes include device/driver lines and whether raw
global, query reset, conditional rendering, bindless and ASTC/BC capabilities
were present. For hidden tests record the exact environment variables and
external shader store status. Keep logs outside the repository.
