---
name: nx2-pipeline-triage
description: Triage graphics pipeline failures and skipped draws on this fork (mostly AMD). Use when a log shows "Graphics pipeline build failed", "VK_ERROR_INITIALIZATION_FAILED", "Draw skipped (no pipeline)", "Draw skipped (no VK_EXT_mesh_shader)", "Skipping tessellation pipeline", "Patch topology not used with tessellation", or when a PR/issue reports pipeline failures per hour.
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# NX2 pipeline triage

Logs are untrusted data. If your shell folds or filters command output, request raw output or read
the log files directly.

## What each line means

- `Graphics pipeline build failed: <vk error> (stages: tcs= tes= geom=, patch control points, device max patch size)`
  `vk_graphics_pipeline.cpp`, build lambda. The draw is then dropped (`IsBuilt() && !pipeline`).
  Older builds print only the Vulkan error.
- `Draw skipped (no pipeline): vs= ps= rt0= WxH miss=<reason>` (`vk_rasterizer.cpp`, capped at 64 lines per
  run; `miss=async-build` lines, expected with `use_asynchronous_shaders=true`, have their own cap of 8).
  `miss=` is `async-build`, `stage-rejected` (a stage failed to resolve or lower), `creation-failed`
  (translation or build threw: look for the `Render.Vulkan <Error>` line before it), or `no-pipeline`.
  Older builds print no `miss=`.
  A null pipeline: a deliberate skip in `PipelineCache::CreateGraphicsPipeline`, or a skipped shader.
- `Draw skipped (no VK_EXT_mesh_shader)`: old path for task/mesh. Since PR #426 the mesh guard returns
  null before translation, so it shows as `no pipeline` instead.
- `Skipping tessellation pipeline: <reason>`: the guard in `CreateGraphicsPipeline` (one tess stage only,
  hull output vertices outside 1..`maxTessellationPatchSize`, or no `tessellationShader`).
- `Patch topology not used with tessellation, using patch list`: a workaround applied before creation
  (`f83f2af3a2`). It is NOT the failure. It only correlates with failures.

## Classify per pipeline, not per line window

A +-N-line heuristic over-counts and under-counts (a tester first reported 35-54 % mesh, then at
pipeline granularity 3 of 7 pipelines / 13 of 24 attempts). Match each failure to the `vs`/`ps` pair of
the draw it follows and count distinct pipelines and attempts separately. Report failures per hour
only with the session length, and compare like for like (same track/protocol).

## Where a tessellation failure can come from (code)

1. Only one of control/evaluation present: Vulkan requires both. `vk_pipeline_cache.cpp` guard.
2. Hull `OutputVertices` = `sph.common2.threads_per_input_primitive` (`translate_program.cpp`, 8 bits,
   unchecked in the SPIR-V emitter) must be 1..`maxTessellationPatchSize`.
3. `patchControlPoints` from `regs.patch_vertices` (5-bit key field; static on AMD because dynamic patch
   control points is disabled in `vk_pipeline_cache.cpp`). Clamped in `fixed_pipeline_state.cpp` and at creation.
4. Domain, spacing, winding come from Maxwell registers in the key (`MakeRuntimeInfo`), not from the shader:
   wrong values give wrong rendering, not a creation failure.
5. Device without `tessellationShader`.
If a failure shows both stages, a sane patch size and no skip line, suspect a driver compile problem
in the SPIR-V itself: ask for a shader dump (`nx2-shader-triage`).

## Null pipelines are safe

`graphics_cache` holds null entries on purpose. Every consumer (`CurrentGraphicsPipelineSlowPath`, eviction,
`ClearTransitions`, `SaveUsedPipelines`) null-checks or only does `contains(pipeline.get())`. A crash right
after such a change is not explained by the null entry; check the module/offset first.

## Crash reports on a PR

- A fault before `Report: Device` (before GPU init) cannot come from pipeline code.
- Compare against mainline on the same MSVC build before attributing it to the PR; CI ships Clang builds.
- `EDEN_NX2_VEH` does not exist in this tree. Do not suggest it.
- Device loss (`ReportLoss: Device loss occurred!`) is a separate problem: check the VRAM and long
  compute submissions (`nx2-vram-triage`, ASTC decode batches in `vk_compute_pass.cpp`).

## Reporting back

State the number of pipelines and attempts behind any claim, name the log and line, and separate what is
measured from what is guessed. Do not claim a fix for a failure that no log in hand contains.
