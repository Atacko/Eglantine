# NVN HLE IPC and SDK objects

## Source paths

- `src/core/hle/nvn/bridge.cpp`, `bridge.h`, `dynsym.cpp`, `dynsym.h`,
  `thunk_encoding.cpp`, `thunk_encoding.h`, `hle_call.h`, `aapcs64.h`
- `src/core/hle/nvn/function_table.cpp`, `function_table.h`,
  `functions_*.cpp` for buffer, cmdbuf, cmdbuf bind, device, dlss, event,
  native image, nv, pool, program, queue, sampler, state, sync, texture and
  window entry points
- `src/core/hle/nvn/hle_runtime.cpp`, `hle_runtime.h`, `config.h`,
  `hle_running.h`, `present_pacing.h`
- `src/core/hle/nvn/sdk_device_info.cpp`, `sdk_dlss_layout.cpp`,
  `sdk_impl_table.cpp` and headers
- Shared ABI files under `src/video_core/nvn/`: `nvn_types.h`,
  `nvn_enums.inc`, `nvn_functions.inc`, `nvn_signatures.inc`,
  `guest_layouts.h`, `state_layouts.h`

## Behavior and risk

This layer intercepts guest NVN calls, decodes AAPCS64 arguments and
in-place SDK builder layouts, maps guest handles to recorder objects, and
forwards work through a sink. It is active only when
`Settings::ResolveNvnHle` selects HLE, which requires a Switch 2 program and
either `EDEN_NX2_NVN_HLE` (anything except `0` enables it) or `graphics_path =
Hle`. With HLE off, the bridge's first NVN call finds no sink and passes
through to the game's own NVN.

Risk concentrates in guest ABI details that a wrong offset or width silently
corrupts: opaque object sizes, builder and state bit-field layouts, table
signatures, shape of SDK `GetProcAddress` tables, thunk return paths, event and
fence completion, handle generation across boots, and lifecycle shutdown while
a guest thread is inside a call. Device, queue, pool, texture, sampler,
program, sync, event, window and DLSS state must reset per boot and survive a
renderer being destroyed before guest threads stop. The tests here operate
mostly on fake sinks, fake guest memory and captured layout bytes.

## Tests, tags, and files

- `src/tests/nvn/hle_core.cpp`: `[nvn]` device info and modes, initialize and
  builder flags, queue memory and finish, window slots/crop/defaults, program
  shader refusal, SDK proc-name table. Some tests use
  `EDEN_NX2_MAX_FRAMES_IN_FLIGHT`.
- `src/tests/nvn/hle_device.cpp`: `[nvn][hle][hle-device]` `nv::InitializeGraphics`,
  `nv::FinalizeGraphics`, device finalize/debug/domain id/fast-clear and
  no-op/query handlers.
- `src/tests/nvn/hle_queue.cpp`: `[nvn][hle][hle-queue]` queue builder getters
  and priority, zero/no-op handlers, finalize, flush, error/memory queries,
  acquire texture.
- `src/tests/nvn/hle_window.cpp`: `[nvn][hle][hle-window]` window builder
  getter/setter round trips, active textures, native window, HDR content and
  display metadata, finalize, debug label.
- `src/tests/nvn/hle_cmdbuf.cpp`: `[nvn]` command-buffer memory and callbacks,
  draw/indirect/dispatch/task-mesh arguments, transform feedback, barriers,
  counters, reports, events, fences, sync waits, copy/clear/downsample, push
  constants, uniform updates; `[nvn][hle][hle-cmdbuf]` integer clear and
  conservative-raster/subpixel no-ops.
- `src/tests/nvn/hle_cmdbuf_bind.cpp`: `[nvn]` state objects, programs, vertex
  state and streams, uniform/storage buffers, textures/samplers and pools,
  render targets, clears, viewport/scissor/depth, stencil, blend, rasterizer,
  conditional render, stage and stride rules.
- `src/tests/nvn/hle_resources.cpp`: `[nvn]` pool/buffer/texture-pool/sampler-pool
  builders and initialize, program stages and `SetShadersExt`, sync
  wait/timeout/completion, event signal modes; `[nvn][hle][hle-resources]`
  native-handle pool builder, pool debug-label no-op, program scratch bytes and
  fenced GL sync refusal.
- `src/tests/nvn/hle_state.cpp`: `[nvn][state]` state layout bit fields, blend,
  color, channel mask, multisample, polygon, depth-stencil, vertex attribute and
  stream state, defaults, sampler defaults; `[nvn][hle][hle-state]`
  `GetSampleLocations` no-op.
- `src/tests/nvn/hle_texture.cpp`: `[nvn]` builder offsets and defaults, sizes,
  texture initialize, storage and sparse tile layout, views, texel access on
  linear/block-linear/3D textures, sampler builder and initialize;
  `[nvn][hle][hle-texture]` raw/storage class getters, ZCull size, NVX surface
  query, texture debug-label no-op, sampler LOD snap and debug-label no-op.
- `src/tests/nvn/hle_dlss.cpp`: `[nvn][dlss]` builder and parameter layouts,
  optimal settings, storage sizes, initialize/finalize/resize, game sequence,
  evaluate recording and SDK network layouts.
- `src/tests/nvn/hle_native_image.cpp`: `[nvn][nativeimage]` native image pool
  and texture construction and refusal cases; `[nvn][hle][hle-texture][nativeimage]`
  initialize/texture-from-native/finalize round trip.
- `src/tests/nvn/bridge.cpp`: `[nvn][bridge]` AAPCS64 spilling, alignment,
  composites and returns, thunk slots and regions, dynsym probe/rewrite,
  `PrepareSdk`, counting thunks, GetProcAddress hooks, return trampoline fault
  handling. Some cases are `_WIN32`-only or otherwise platform-gated;
  `[nvn][hle][bridge]` SVC dispatch into a representative HLE handler of each
  group.
- `src/tests/nvn/sdk_device_info.cpp`: `[nvn][sdkinfo]` SDK switch constants,
  NVN2 shape refusal, standalone loader API version, device integer and SDK
  generation.
- `src/tests/nvn/sdk_dlss_layout.cpp`: `[nvn]` SDK generation sizes and network
  layouts.
- `src/tests/nvn/sdk_impl_table.cpp`: `[nvn][sdkimpl]` implementation table
  discovery, copy agreement and texture handle null rule.
- `src/tests/nvn/types.cpp`: `[nvn]` opaque sizes, plain struct sizes and
  offsets, layout status table, enum values, function table, signatures and
  names.txt check.
- `src/tests/nvn/lifecycle.cpp`: `[nvn][lifecycle]` boot counter, detached
  gate, detach callback wait, two boots in one process, unreleased boot cleanup
  and failure callback propagation.

## Runnable commands

```sh
ninja -C build -j"$(nproc)" tests
./build/bin/tests "[nvn][hle]"
./build/bin/tests "[nvn][bridge]"
./build/bin/tests "[nvn][dlss]"
./build/bin/tests "[nvn][state]"
./build/bin/tests "[nvn][sdkinfo]"
./build/bin/tests "[nvn][sdkimpl]"
./build/bin/tests "[nvn][nativeimage]"
./build/bin/tests "[nvn][lifecycle]"
./build/bin/tests "[nvn]"
```

Use `nvn-verify.py test` for a logged run, for example
`python3 scripts/nvn-verify.py test "[nvn][bridge]"`.

## Fixtures and prerequisites

Most cases use fake sinks, captured guest memory and compiled layout tables.
No Vulkan device is needed for ordinary HLE layout tests. `types.cpp` includes
`NVN function table matches names.txt`, which skips unless `EDEN_NVN_NAMES` is
set. Several bridge tests
fault the guest deliberately and encapsulate platform-specific fault handling;
read the case before expecting it on every OS.

## OS and platform notes

The bridge and thunk code contains `_WIN32` branches and tests for
return-trampoline faults and Windows-specific paths. The HLE runtime uses a
Windows process/logging branch in `hle_runtime.cpp`. Android app builds compile
the HLE path but do not enable the desktop Catch2 `tests` target. Do not infer
Windows behavior from Linux runs.

## GPU, vendor, and capability notes

This feature is CPU-side ABI and state logic. It does not require a specific
GPU vendor. Its sink contract feeds the recorder and Vulkan replay, so a
layout or lifecycle defect can appear later as a draw or compute failure; run
the owning recorder or replay tag when a sink-visible contract changes.

## Coverage status

`hle_rig.h` calls handler bodies directly, with `[nvn][hle]` tests added for
the previously unnamed handlers in `src/core/hle/nvn/functions_*.cpp`; the
bridge/SVC dispatch path is covered by a representative handler per group in
`bridge.cpp`. All rows below are CPU-only: fake sinks and guest memory, no
Vulkan device required.

| Group | Handlers | Status |
| --- | --- | --- |
| Process init | `nvInitializeGraphics`, `nvFinalizeGraphics` | `cpu-only` |
| Device | `nvnDeviceFinalize`, `nvnDeviceApplyDeferredFinalizes`, `nvnDeviceFinalizeCommandHandle`, `nvnDeviceGenerateDebugDomainId`, `nvnDeviceIsExternalDebuggerAttached`, `nvnDeviceRegisterFastClear`, `nvnDeviceRegisterFastClearIndex`, `nvnDeviceSetDebugLabel`, `nvnDeviceSetIntermediateShaderCache`, `nvnSetExternalDebuggerEnabledNVX` | `cpu-only` |
| Queue and queue builder | `nvnQueueFinalize`, `nvnQueueFlush`, `nvnQueueGetError`, `nvnQueueGetTotalMemoryUsed`, `nvnQueueAcquireTexture`, `nvnQueueSetDebugLabel`, `nvnQueueBuilderGetFlags`, `nvnQueueBuilderGetMemory`, `nvnQueueBuilderGetMemorySize`, `nvnQueueBuilderGetZero`, `nvnQueueBuilderNoOp`, `nvnQueueBuilderSetQueuePriority` | `cpu-only` |
| Window and window builder | `nvnWindowFinalize`, `nvnWindowSetDebugLabel`, `nvnWindow{Get,Set}NumActiveTextures`, `nvnWindow{Get,Set}HdrContentMetadata`, `nvnWindowGetHdrDisplayMetadata`, `nvnWindowGetNativeWindow`, all `nvnWindowBuilder{Get,Set}*` (color space, device, HDR metadata, native window, active textures, present interval, texture) | `cpu-only` |
| Texture and native image | `nvnTextureInitializeFromNativeImage`, `nvnTextureGetStorageClass`, `nvnTextureGetRawStorageClass`, `nvnTextureBuilderGetRawStorageClass`, `nvnTextureGetZCullStorageSize`, `nvnTextureGetNvRmSurfaceNVX`, `nvnTextureSetDebugLabel`, `nvnNativeImageInitialize`, `nvnNativeImageFinalize` | `cpu-only` |
| Command buffer | `nvnCommandBufferClearTextureInteger`, `nvnCommandBufferSetConservativeRasterDilate`, `nvnCommandBufferSetConservativeRasterMode`, `nvnCommandBufferSetSubpixelPrecisionBias` | `cpu-only` |
| Other objects | `nvnSamplerBuilderSetLodSnap`, `nvnSamplerSetDebugLabel`, `nvnPoolSetDebugLabel`, `nvnMemoryPoolBuilderSetNativeHandleNVX`, `nvnMultisampleStateGetSampleLocations`, `nvnProgramGetScratchBytesPerWarp`, `nvnSyncInitializeFromFencedGLSync` | `cpu-only` |

Getter/setter pairs are round-trip tested with defaults and distinct values.
Recording and lifetime handlers check the recorded command, sink call, tag or
state change; debug-label, no-op and NVX query handlers check the return value
and that observable state is unchanged. No `[!shouldfail]` tests are recorded
for these handlers.

## Known gaps

- `types.cpp` names.txt verification is optional and skips without external
  data.
- Bridge thunk/fault behavior has platform branches and no uniform cross-OS
  verification run recorded here.
- HLE tests use fake sinks; they do not prove live game rendering unless paired
  with a bounded game run.
- The feature map does not claim every SDK entry point has a direct test; use
  `functions_*.cpp` and test names together to distinguish covered paths.

## Evidence

Capture the tag command and Catch2 summary. For layout changes include the
specific test case names and assert values, not only exit status. For lifecycle
or shutdown changes include a run that exercises boot/shutdown paths and record
any platform-specific skip. Store logs under the run directory outside the
repository.
