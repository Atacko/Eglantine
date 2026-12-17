# Eglantine NVN feature map

These files map the NVN HLE, recorder, emulated GPU lowering and Vulkan replay
subsystems to their source paths, tests, runnable commands, prerequisites,
platform notes, GPU capability gates, gaps and evidence. Use them with
`.claude/skills/verify-eglantine-nvn/SKILL.md`.

Every GPU-backed test can return success while a case reports `SKIP`. Treat a
skip as unverified coverage and record the skip text. `nvn-doctor.sh` prints
the current count: `--list-tests "[nvn]"` counts hidden tests that also carry
`[nvn]`, while a run of `"[nvn]"` executes only the public ones.

## Status vocabulary

Every row in a feature file's coverage table uses one of these states:

| Status | Meaning |
| --- | --- |
| `verified` | A test exercises the path and passed on a named local device, with evidence |
| `cpu-only` | Tests cover the CPU-side logic; the Vulkan path is not executed |
| `skipped` | Tests exist, but every recorded local run skips them for a missing capability or input |
| `gap` | No test exercises the module or handler |
| `broken` | A test or run shows a known failure; link the issue |

A row moves to `verified` only with a run on the developer's machine. The
reference platform is the developer's own OS and every Vulkan device it
exposes; a result on one device or driver says nothing about another. Record
the device and driver with the status change.

| Feature | Source paths | Primary tests and tags | File |
| --- | --- | --- | --- |
| NVN HLE IPC and SDK objects | `src/core/hle/nvn/` | `hle_*.cpp`, `bridge.cpp`, `sdk_*.cpp`, `types.cpp`, `lifecycle.cpp`; `[hle]`, `[nvn]`, `[bridge]`, `[dlss]`, `[state]`, `[sdkinfo]`, `[sdkimpl]`, `[nativeimage]`, `[lifecycle]` | [hle-ipc.md](./hle-ipc.md) |
| Recorder, command stream, and queue sync | `src/video_core/nvn/`; `nvn_command_stream.*` under `src/video_core/renderer_vulkan/nvn/` | `recorder.cpp`, `queue_sync.cpp`, `command_stream.cpp`, `uniform_snapshot.cpp`, `types.cpp`; `[recorder]`, `[nvn-encode]`, `[nvn-uniform]`, `[mkw]`, `[nvn-scalar]` | [recorder-queue-sync.md](./recorder-queue-sync.md) |
| Vulkan replay: draws, passes, present, debug | `src/video_core/renderer_vulkan/nvn/nvn_context.*`, `nvn_draw*`, `nvn_pass_state.h`, `nvn_barrier*`, `nvn_screenshot.*`, `nvn_gpu_profile.*`, `nvn_debug.*` | `draw.cpp`, `pass_state.cpp`, `present_pacing.cpp`, `screenshot.cpp`, `rescale.cpp`, `upscale.cpp`, `frame_gen.cpp`, `game_dlss.cpp`, `indirect.cpp`, `gpu_profile.cpp`, `costsplit.cpp`, `timestamps.cpp`, `draw_debug.cpp`; `[pass_state]`, `[present]`, `[screenshot]`, `[rescale]`, `[upscale]`, `[frame-gen]`, `[game-dlss]`, `[costsplit]`, `[timestamps]` | [vulkan-replay-draws.md](./vulkan-replay-draws.md) |
| Vulkan replay: memory pools, textures, sparse, formats | `src/video_core/renderer_vulkan/nvn/nvn_resources.*`, `nvn_storage.*`, `nvn_sparse*`, `nvn_texture_layout.*`, `nvn_astc_gpu.*`, `nvn_bc_encode.*`, `nvn_write_back.*`, `nvn_pool_mirror.*` | `vulkan.cpp`, `memory.cpp`, `astc_bc.cpp`, `astc_gpu.cpp`, `sparse_layout.cpp`, `untile_gpu.cpp`, `write_back.cpp`, `pool_mirror.cpp`, `line_guard.cpp`, `backing_log.cpp`; `[memory]`, `[sparse]`, `[mirror]`, `[line_guard]`, `[pool_mirror]`, `[backing]`, `[nvn-bc-mips]` | [vulkan-memory-textures.md](./vulkan-memory-textures.md) |
| Compute and NVN shader lowering | `src/video_core/renderer_vulkan/nvn/nvn_compute.cpp`, `src/video_core/nvn/shader/`, `src/video_core/nvn/shader/nvn_compute_bank.*`, `nvn_program_map.*` | `compute.cpp`, `compute_vulkan.cpp`, `ampere_exec.cpp`, `ampere_direct_exec.cpp`, `shaders.cpp`, `shaders_position.cpp`, `raw_global.cpp`, `shaders_containers.cpp`; `[compute]`, `[shaders]`, `[mesh]`, `[ampere_exec]`, `[ampere_direct_exec]`, `[raw-table-rebuild]`, hidden `[.coverage]`, `[.coverage-worker]`, `[.compute-census]` | [compute-shaders.md](./compute-shaders.md) |
| Pipeline cache state, disk cache, and GPL | `src/video_core/renderer_vulkan/nvn/nvn_pipeline_*`, `nvn_program_warmup.*`, `nvn_descriptor_template.h` | `pipeline_cache.cpp`; `[pipeline-lookahead]`, `[shader-refresh]`, `[portable-discovery]`, `[nvn-preload-demand]`, `[nvn-shader-parts]`, `[nvn-query-bank]`, `[nvn-mkw-preload-order]`, `[shader-cache-transition]`, `[vtxhle]` | [pipelines-cache.md](./pipelines-cache.md) |
| Platform, vendor, and capability gates | All three NVN directories plus `src/tests/main.cpp` and `src/tests/CMakeLists.txt` | Capability-gated cases across `src/tests/nvn/`; doctor and skip catalog | [platform-capabilities.md](./platform-capabilities.md) |

## Open coverage gaps

These modules and handler groups have no direct test as of the map's creation.
The owning feature file holds the detail.

| Area | Gap | Owner file |
| --- | --- | --- |
| Streamline DLSS evaluation | `nvn_game_dlss.cpp` `Evaluate`/`FreeViewport` need `ENABLE_NVIDIA_DLSS` (Windows x86_64 with clang-cl or MSVC, `EGLANTINE_STREAMLINE`); `[nvn][game-dlss]` covers defaults and the DLSS fallback and skips Streamline calls on Linux | [vulkan-replay-draws.md](./vulkan-replay-draws.md) |
| GPU draw conversions | `nvn_mesh_indirect.*`, `nvn_quad_indirect.*`, `nvn_vertex_stage_gpu.*`, `nvn_alias_gpu.*` | [vulkan-replay-draws.md](./vulkan-replay-draws.md) |
| Diagnostics | `nvn_pathdiff.cpp`, `nvn_diag_textures.*`, `nvn_draw_log.cpp`, `nvn_pipeline_log.*` | [vulkan-replay-draws.md](./vulkan-replay-draws.md), [pipelines-cache.md](./pipelines-cache.md) |
| Test infrastructure | Duplicated headless Vulkan helpers, always `devices[0]`, Windows-only default paths | [platform-capabilities.md](./platform-capabilities.md) |

Pick the owning feature file from the source paths, run its commands, then run
the neighboring tags that share the sink or replay path. Update the owning file
when a test, tag, skip condition, environment variable, source module or known
gap changes.
