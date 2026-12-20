---
name: nx2-vram-triage
description: Diagnose VRAM exhaustion, texture-cache threshold and VMA fragmentation problems on this fork (AMD and NVIDIA). Use when a log shows "over the memory budget", "does not fit; using an unbacked sparse image", "placed in host memory", "Out of device memory: keeping", VMA heap lines at their budget, a flood of image failures before a crash, or when asked about VMA slack, block size, dedicated allocations or collector thresholds.
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# NX2 VRAM triage

Another person is investigating the general memory issues: keep changes here small, state what is
measured and what is assumed, and do not add diagnostics unless asked.

## The pieces

- `TextureCache::TickFrame` (`texture_cache.h`) sets the collector thresholds. For native (Switch 2)
  programs, every 30 frames: `critical = budget - min(margin + out-of-memory margin + slack
  margin, budget / 2)`, `expected = critical - margin`, with `margin = min(budget / 8, 1 GiB)`.
- `budget` is `Device::GetDeviceMemoryBudget()` (main device-local heap's driver budget). The
  collector compares it with `Device::GetDeviceMemoryUsage()`, which uses `AllocatedUsage`: the
  driver's usage MINUS the unused part of VMA's blocks. That exclusion exists on purpose
  (commit `d294001f41`: evicting images did not lower the driver's usage because blocks stay
  partly used, so the collector evicted thousands in a row).
- The exclusion hides the slack from the thresholds, so `73fd5a489e` reserves it
  (`GetDeviceMemorySlack`, capped at 1.5 GiB, rises at once, falls 16 MiB per check).
- `MemoryAllocator::CreateImage` (`vulkan_memory_allocator.cpp`): within-budget try, relaxed try
  (counts a pressure event), host-memory try (counts nothing), then the sparse unbacked fallback
  (counts a pressure event unless the image is "huge", over 2^28 texels). Huge images always
  take the unbacked path. Each pressure event adds 512 MiB (max 3 GiB) to the out-of-memory
  margin, which decays 128 MiB per 600 quiet frames.
- VMA blocks are 64 MiB (`preferredLargeHeapBlockSize`, was 256 MiB); VMA dedicates allocations
  over half a block (32 MiB). `CreateImage(ci, dedicated)` exists for short-lived images only.

## Log lines (read them as a time series)

`Texture cache: device memory N MiB (expected, critical), M images` and the `VMA heap h: usage U
of budget B, VMA blocks K` lines are logged together every 600 frames. Heap order differs per
GPU: the VRAM heap is the one whose usage approaches its budget. `usage == budget` means the heap
is full as far as the driver is concerned; it can stay there for many minutes without failures
(Windows pages memory out), so it is not a failure by itself.

Failure signature on a tester log: pressure events, then the log ends mid-line within about a
second (the process was killed). Compare time from the huge `8192x8192x1 (12 levels, 68 layers)`
unbacked image to the first failure.

## Measuring slack

```
python3 -I tools/nx2/vma_slack.py logs/*.txt        # add --series for a time series
```

slack = sum(heap usage) - texture-cache device memory. Typical values (tester logs): 120-300 MiB
early in a session, 1.0-1.6 GiB on 16 GB cards later (8-22% of blocks), up to 3.3 GiB on an RX 9070.
Slack from different memory types is mixed: buffer blocks cannot serve images. Tiny images (8x8)
failed while about 1.5 GiB of slack existed, so not all slack is reusable; the logs cannot tell how
much (per-type unused range data is not logged).

## Comparing ways to cut slack

```
VMA_INC=$(dirname "$(find .cache/cpm/vulkanmemoryallocator -name vk_mem_alloc.h -print -quit)")
g++ -std=c++20 -O2 -w -I "$VMA_INC" -o vma_churn_sim tools/nx2/vma_churn_sim.cpp && ./vma_churn_sim 12000 300
```

It replays synthetic churn through VMA's own block metadata (virtual blocks). The workload is an
assumption (see the file header): trust the ranking, not the absolute numbers, until a real
allocation trace replaces it. What it showed (12 GB working set, slack p50):

| Option | Slack | Cost |
|---|---|---|
| 64 MiB blocks, default (today) | 2.8 GiB | - |
| `VMA_ALLOCATION_CREATE_STRATEGY_MIN_MEMORY_BIT` | 2.7 GiB | none, but only about 2-5% |
| 32 / 16 MiB blocks | 1.5 / 0.9 GiB | more blocks; more images become dedicated |
| dedicated for images of 16 MiB and up | 1.6 GiB | about 12 dedicated allocations per eviction round |
| dedicated for images of 8 MiB and up | 1.1 GiB | about 37 per round, about 340 live |

VMA already tries the fullest blocks first for the default strategy, so the strategy flag is not
the lever. Defragmentation (`vmaBeginDefragmentation`) does not fit: images are bound objects that
would have to be recreated.

## Pitfalls

- A "does not fit" flood is not proof of exhaustion: check heap usage vs budget in the lines
  before it, and the texture cache's own figure against its critical threshold.
- The thresholds jump by several hundred MiB within a second on Windows (budget flapping); log
  lines `Memory margins: base, out of memory, block slack` show the parts.
- Builds matter: the slack margin exists only from `73fd5a489e`, the pressure counter from
  `eff0fe3bbf`. Check the version line of a log before drawing conclusions.
