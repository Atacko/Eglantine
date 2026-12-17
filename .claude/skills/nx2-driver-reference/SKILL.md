---
name: nx2-driver-reference
description: Look up Vulkan spec text and Mesa (ANV, RADV) driver source for vendor-specific questions on this fork. Use when judging whether a change is safe on Intel, AMD or NVIDIA, e.g. subgroup size control, requiredSubgroupSizeStages, mesh/task shaders, pipeline cache synchronization, VUIDs, or when a PR claims a driver bug.
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Driver and spec reference

Reference trees are not vendored. Point `EGLANTINE_DRIVER_REFERENCE_DIR` at a directory that contains:

- `mesa/`: a Mesa checkout. Use it for ANV (`src/intel/vulkan`), RADV (`src/amd/vulkan`) and the shared runtime (`src/vulkan/runtime`).
- `Vulkan-Docs/`: the Khronos spec source. Prose in `chapters/*.adoc`, VUIDs next to the commands they apply to, extension text under `appendices/`.
- Optional vendor-impact notes, such as `PR684-intel-arc-fixes-vendor-impact.md`.

If the variable is unset, check `../driver-reference` beside this repository and clone the read-only upstream checkouts when needed. The web hosts (gitlab.freedesktop.org, phoronix) may block fetches, so grep local trees first.

All paths in the table below are relative to `$EGLANTINE_DRIVER_REFERENCE_DIR`.

## Quick lookups

| Question | Where |
|---|---|
| Subgroup limits and required stages, ANV | `mesa/src/intel/vulkan/anv_physical_device.c` (search `requiredSubgroupSizeStages`) |
| Subgroup limits and required stages, RADV | `mesa/src/amd/vulkan/radv_physical_device.c` (search `requiredSubgroupSizeStages`, `taskmesh_stages`) |
| How a required size is applied | `mesa/src/vulkan/runtime/vk_pipeline.c` (`vk_set_subgroup_size`), `mesa/src/amd/vulkan/radv_pipeline.c` (only 32 or 64 accepted) |
| Spec rules for required subgroup size | `Vulkan-Docs/chapters/pipelines.adoc`, VUID-VkPipelineShaderStageCreateInfo-pNext-02755 to 02759, and the 02760 to 02762 VUIDs on `VkPipelineShaderStageRequiredSubgroupSizeCreateInfo` |
| Pipeline cache threading | `Vulkan-Docs/chapters/pipelines.adoc` (cache sections) and `VkPipelineCacheCreateFlagBits` |

Verified facts (Mesa checkout dated 2026-11-07):
- ANV: min subgroup 8 (16 on ver >= 20), max 32. `requiredSubgroupSizeStages` = compute | task | mesh.
- RADV: GFX10+ min 32, max 64, required stages = compute | fragment | task/mesh (only if `radv_taskmesh_enabled`). Older GFX reports min = max = 64 and no required stages.
- RADV aborts on a required size other than 32 or 64, which is fine while the code only requests `GuestWarpSize` = 32.
- Spec VUID 02756: for compute, task and mesh stages the local workgroup size must be <= requiredSubgroupSize * `maxComputeWorkgroupSubgroups`.

## Method

1. Grep the trees for the exact field or VUID before asserting vendor behaviour.
2. State whether a claim came from this source, from memory, or is unverified.
3. Vendor gating in this repo lives in `vulkan_device.cpp` (driver ID checks) and `vulkan_device.h` (`IsGuestWarpSizeSupported`, `IsExtSubgroupSizeControlSupported`, `CanReadPipelineCacheDuringBuilds`). NVIDIA and Windows AMD drivers have no source here, so say so.
