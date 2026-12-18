# Performance optimization plan: fix/amberlith-and-oot-rendering

Source: code review on 2026-11-30 of the 44 commits on `fix/amberlith-and-oot-rendering` that are not on `nx2-experimental`.
Three reviewers each covered one area: NVN/VTX-HLE, shader recompiler and pipelines, and core video_core/Vulkan.
The impact ratings below come from the initial review. Tier 1 measurements are recorded after the checklist.

- **Verified:** I read the code and confirmed the finding.
- **Reported:** a reviewer found it, but I have not re-checked it.

Desktop defaults to GPU accuracy **High** (`src/common/settings.h:585`). So every `Settings::IsGPULevelHigh()` branch applies to desktop users by default.

## Tier 1: cheap, low risk, large expected gain

- [x] **Viewport depth range in every graphics pipeline key.**
  - Where:
    - `fixed_pipeline_state.cpp:317-328`, dirty-tracked at `:157` (from `a6e78383ad`).
    - Copied into `RuntimeInfo` at `vk_pipeline_cache.cpp:379` and serialized at `stage_cache.cpp:472`.
  - Problem: only `EmitSetFragDepth` (`emit_spirv_context_get_set.cpp:548`) uses the range. Yet every distinct non-[0,1] range rebuilds the fragment SPIR-V and the pipeline, even for shaders that never write depth.
  - Fix: zero the field unless the fragment program writes depth (`info.stores_frag_depth`). The stage hashes are refreshed just before `state.Refresh`, around `vk_pipeline_cache.cpp:1101`.
  - Better fix: pass min/max as a push constant, or use `VK_EXT_depth_clamp_control` dynamic state where it is available.
  - The shader header identifies fragment depth writers. Other pipeline keys omit the range, including when reading existing cache records.
- [ ] **Alpha-test reference is not rounded at High accuracy.**
  - Where: `fixed_pipeline_state.cpp:388`.
  - Problem: this reintroduces one pipeline per frame of each alpha-tested fade. The deleted comment put that at about 84% of one title's runtime pipelines.
  - Preserve the full reference as a push constant. The fragment shader compares its floating-point alpha before render-target conversion, so 1/255 rounding can change which fragments pass even for an 8-bit target.
  - Related: `BlitImageHelper::DrawTexture` (`blit_image.cpp:859`) also keys on the raw `alpha_reference`.
  - Deferred pending the push-constant change.
- [x] **VRAM budget queried on every bindless draw.**
  - Where: `nvn_bindless.cpp:714-724`.
  - Problem: each call costs 2× `vkGetPhysicalDeviceMemoryProperties2` and 3× `vmaGetHeapBudgets`. These run before the `prime_count`/`prime_bytes` early return. While priming is paused at the VRAM budget (8 GB AMD), they run on every bindless draw indefinitely.
  - Fix:
    - Move the sub-budget early return ahead of the queries.
    - Cache budget and usage per `flight.seq`.
    - While paused, skip the queries until the next submission.
  - Priming samples memory lazily once per submission. It accounts for subsequent cache growth and planned uploads using the cached sample.
- [x] **`getenv` per instruction.**
  - Where: `ampere/instruction.h:53` (`LowerExtended()`), called twice per ULDC (`control_flow.cpp:185`, `:189`, `:1249`, `:1305`). `ResolveTensorMode` is called per HMMA (`control_flow.cpp:1015`, `translate/impl/tensor.cpp:17`).
  - Analysis reads `LowerExtended` once per program. Tensor validation and translation share the cached environment override.

### Tier 1 measurements

- **OoT in Fast mode.** The same uncapped Kokiri Forest scene averaged 47.8 FPS over 1,200 steady frames in each build (20.915 ms before and 20.923 ms after). Both runs queued 1,004 pipelines from the same warm cache at startup. Neither logged a runtime graphics pipeline build over 2 ms.
- **Mario Kart World in Fast mode with VTX-HLE.** The warm baseline held about 60 FPS in the course sequence. The updated build hit repeated five-second NVN event timeouts, including on a retry that loaded 752 cached pipelines. The runs did not provide comparable frame-time or pipeline-count measurements. Neither reached bindless texture priming, so this route did not measure the effect of caching VRAM queries.
- **Accuracy.** Amberlith 1.2.0 in Accurate mode matched all 868 prior results (854 passes and the same 14 failures). All 111 Ampere and memory-tracker tests and all four targeted Vulkan Amberlith and NVN bindless tests passed.

## Tier 2: review of accuracy trade-offs from `e723c9fa05`

- [x] **Drop hot-page tracking for emulated GPU buffers.**
  - The earlier 1.2 ms/frame estimate included once-per-frame upload reuse, which can miss CPU writes between draws. Uploading on every use preserves those writes and incurs extra copies.
  - In OoT at High accuracy with the emulated Vulkan GPU and the speed limit disabled, the last 600 gameplay frames averaged 33.54 ms (29.8 FPS) with normal tracking and 55.81 ms (17.9 FPS) with hot pages. Both runs started without compatible disk pipelines. Frame captures confirmed the same Kokiri Forest scene.
  - A separate emulated GPU test reported a drop from about 52 FPS to 30 FPS or lower with hot pages enabled. Removed the experiment, including the `EDEN_NX2_HOT_PAGES` switch. Uploads restore normal tracking even for repeatedly written pages.
- [ ] **Keep synchronous readback for GPU-modified textures at High accuracy.**
  - `texture_cache.h` waits when it finds a downloadable GPU-modified image. Compute writes, DMA, and aliases can leave such images dirty without binding them as render targets.
  - `forced_flushed` is a policy flag. It can be set before a download completes and can outlive a later write. `BindRenderTarget` queues preemptive downloads on binding changes, so testing the current bindings cannot establish that guest memory contains the latest contents.
  - A safe asynchronous path needs to prove that the relevant image generation has been copied back, including every overlapping image that contributes bytes to the read.
- [ ] **Defer GPU-side comparison of pending reports.**
  - `HostConditionalRenderingCompareValues` waits for pending host reports and synchronizes buffer-cache writes before Maxwell's CPU comparison. A pending report may have no corresponding buffer-cache dirty range.
  - The existing Vulkan resolve shader compares two 64-bit operands at offsets 0 and 16 of one buffer and emits a 32-bit predicate. The query lookup maps the operands separately. The GPU path needs proven mappings and report widths, ordered writes from both caches, and valid storage for the predicate. Report rewrites, invalidated reports, short reports, and drivers that skip GPU report publication also need coverage before replacing the fallback.

## Splatoon Raiders present pacing

On the emulated GPU, Splatoon Raiders waits for the current frame at present by default. The game reuses semaphore acquire packets and frame data that suspended GPU channels can still need. GPU splitting stays enabled; `EDEN_NX2_FRAMES_AHEAD=1` overrides the title default for testing.

On a GeForce RTX 4060 Laptop GPU, the first Frye tutorial dialogue averaged 14.29 FPS with synchronous Vulkan presentation and 14.24 FPS with async presentation over matched 18-second windows. GPU utilization was 99–100%, and both captures retained the corrected lighting. The presentation worker did not improve steady performance in this scene.

A Vulkan timestamp capture in the same scene measured 63.45 ms in 180 copies of a 6400×6400 image, out of 67.42 ms for the frame. The 180 render passes of that size totaled 0.43 ms.

At 1× resolution, Vulkan can refresh a feedback snapshot of a large single-level, single-layer color attachment using the bounding rectangle of consecutive scissored writes. The texture cache uses a full copy whenever it cannot verify that the rest of the snapshot is current.

The opening raid transition writes to a 6400×6400 atlas twice between feedback reads. Tracking both writes let 8,191 of the first 8,192 snapshots in the diagnostic run use a partial copy. On the same 1× Mailbox route, the largest frame interval during the atlas burst fell from 2.14 s to 0.25–0.50 s across two runs with the fix. Earlier loading stalls are separate.

Vulkan gives Raiders' 6400×6400 single-level `R16_FLOAT` ink mask full backing even when its guest allocation is sparse. This keeps painted grass visible after the shot's splash clears. The mask has about 78 MiB of texel data before allocation padding; other textures keep their usual backing policy.

With that change, the matched 18-second tutorial window reached 19.74 FPS, up 38% from 14.29 FPS. Median GPU utilization fell from 100% to 39%. The screenshot retained the corrected lighting (mean luma 0.6586 in both runs), and the logs recorded no frame-ahead presents or fence timeouts. This benchmark covers the opening tutorial.

The remaining ~20 FPS plateau in the hidden Wayland test was host presentation backpressure. Changing only Vulkan VSync to **Mailbox** on the same Wayland backend raised the matched 18-second window to **60.02 FPS**. The emulator's 100% speed limit, 1× resolution, emulated GPU, and current-frame fence stayed in effect. The Mailbox screenshot retained the corrected lighting (mean luma 0.6598). X11 with Immediate presentation also held 59.95 FPS.

The per-game recommended settings for Splatoon Raiders offer **VSync: Mailbox**. Apply it in the recommended-settings dialog or set it in the game's graphics properties. Mailbox keeps synchronized presentation and falls back to FIFO on surfaces that do not support it. The recommendation does not change resolution, GPU accuracy, or frame generation. These measurements cover the opening tutorial on an RTX 4060 Laptop GPU running Linux; later raids were not measured.

## Splatoon Raiders one-time level bakes

Raiders renders lighting probes and other level data with depth-tested draws into color targets that have no earlier output, then samples the result for the rest of the level. With asynchronous shaders and a cold pipeline cache, those first draws were skipped while their pipelines translated. The bake kept recycled allocation contents, and the scene stayed blown out and tinted (reported as a discoloration after entering a raid, with ink unusable until the level was re-entered).

Vulkan now waits for a Raiders draw into such a target instead of skipping or deferring it (`PipelineCache::OneTimeColorDraw`), including when another draw already queued the translation. Warm pipelines and cached loads are unchanged; the first entry after a shader cache clear can take longer while those pipelines build.

The entry to Alphreydo Buried Ruins sublevel 1 at 1× reproduced the fault with a fresh `XDG_CACHE_HOME`: the first gameplay frame was white and magenta instead of the dark green ruins. Disabling asynchronous shaders (zero skipped draws) rendered it normally, and the final build rendered the same cold entry normally. The other raids were not re-timed.

## OoT at 60 FPS on the emulated GPU

The uncapped Fast-mode Kokiri Forest run at 1× resolution averaged **21.09 ms (47.4 FPS)** over 900 steady frames on a Ryzen 7 9800X3D and RTX 4070 SUPER. It used the emulated Vulkan GPU, Default fence behavior, and no frame generation. The median of the one-second present p90s was 23.07 ms. Reaching a 16.67 ms average requires saving **4.42 ms per frame**. Stable 60 FPS also requires reducing the tail.

The back thread used **18.18 ms of CPU time per frame** and the front used 12.29 ms. Front and back overlap. The present fence returned as soon as the back thread completed the last list. The graphics card reported 57% median device-wide utilization (54–60% in the selected window). Both runs queued 1,040 disk pipelines at startup and the steady windows contained no slow runtime builds. These measurements put emulated GPU command processing on the critical path in this scene.

The detailed runs with `EDEN_NX2_GPU_PROFILE=1` and `EDEN_NX2_SAMPLER=1` averaged 36.86 ms. The timers materially changed throughput. Use their counts and zone rankings as leads and collect benchmark times with both disabled. The back profile processed about 4.5 million ring entries and 106,000 draws per second. Its largest named zones were ring replay and engine methods. Buffer setup, handle reads and image-view resolution also accounted for substantial time. The front spent much of its wall time waiting at semaphore acquires, which overlaps the back's work.

1. **Start with command replay.** Instrument ring batches and method IDs with per-window counters. `GpuSplit::BackLoop` decodes commands and checks for pending waits and hooks between entries. Extend existing ordered state and constant-buffer batching to cover a frequent sequence identified by the counters. Preserve draw begin/end, shadow registers, upload offsets, and the publication points used by fences and semaphore waits. Compare the same guest command stream in verification mode before using the fast path.
2. **Measure draw preparation.** Count which geometry bindings, uniform uploads, and texture handle groups repeat across draws. `GraphicsPipeline::ConfigureImpl` already reuses descriptor payloads after preparing them. The opportunity is to avoid repeated preparation when the inputs are provably current. Track mapping and write generations, preserve per-draw side effects, and cover same-frame CPU and GPU writes before reusing a result.
3. **Check the remaining synchronization and GPU cost.** Break down why `Puller` still drains the back for semaphore acquires. Extend the existing writer proofs only for cases those counters show are common. The current frame fence protects OoT from the guest overwriting data that the back thread still reads. Earlier-frame release caused one-frame flashes. If host GPU work becomes limiting, use GPU timestamps on the heavy passes, including the native anti-aliasing pass.

Use the same save, camera, Fast settings, and warmed route for each A/B. Compare real presents, frame-time tails, and back-thread CPU time. Check Amberlith and repeat a camera pan or scene transition in OoT to catch temporary rendering errors. The NVN mirror-pool and staging work applies to VTX-HLE.

### Constant-buffer replay experiment

`EDEN_NX2_REPLAY_STATS=1` counts replay entries and methods every ten seconds without timing individual calls. In steady Kokiri Forest gameplay the back thread replayed 6.2–6.4 million constant-buffer groups per window, averaging 1.9 words each. It also ran about 15 million groups of non-executable register writes per window.

The revised constant-buffer path reads existing batches directly from the ring. It removes the two temporary arrays used to unpack methods and arguments and preserves the same batch boundaries and per-word fallbacks. In a matched A/B with the counters off, 1,200 steady frames averaged 20.74 ms before and 20.09 ms after. GPUBack CPU time averaged 17.59 ms before and 17.60 ms after. A slow window in the baseline contributed substantially to the frame-time difference. This pair did not establish a replay speedup. Profile the more frequent non-executable register runs before extending the optimization.

### Non-executable register runs

Extending dirty-flag coalescing to non-contiguous register runs left GPUBack CPU time effectively unchanged. The experiment accumulated duplicate dirty flags when no draw was pending and used the existing per-write path when a deferred draw could observe intermediate state. Four runs of the same binary on the warmed Kokiri Forest route used emulated GPU, Fast accuracy, GPU split mode 2, native resolution, uncapped presents and frame generation off. Each run contributed 900 steady frames.

| Run order | Existing replay | Coalesced replay | GPUBack CPU, existing / coalesced |
| --- | ---: | ---: | ---: |
| Existing first | 48.79 FPS | 47.54 FPS | 18.35 / 18.38 ms |
| Coalesced first | 48.24 FPS | 48.76 FPS | 17.78 / 17.79 ms |
| Pooled | 48.51 FPS | 48.15 FPS | 18.07 / 18.09 ms |

On emulated GPU in Accurate mode, all 868 Amberlith case results matched the ordered-batch baseline, with 854 passes and the same 14 failures. The fast path was removed because it did not reduce GPUBack time in OoT. The replay tests now cover both ring encodings, pipeline dirty state, and deferred draw ordering.

Measure draw preparation next. In `GraphicsPipeline::ConfigureImpl`, count how many handle reads revisit the same GPU page across stages and draws. If reuse is high enough, measure keeping page translations across draws while validating the memory manager and map serial and reading fresh handle values each time.

### Lichii-inspired draw and synchronization trials

The Kokiri Forest A/Bs used Fast, emulated GPU split mode 2, default fences, 1× resolution and uncapped real presents. Each arm used the same saved scene and warm shader cache, and contributed 900 steady frames after discarding its first gameplay window. The p90 column is the median of the one-second present p90s.

| Trial | Baseline FPS | Trial FPS | GPUBack CPU, baseline / trial | Present p90, baseline / trial |
| --- | ---: | ---: | ---: | ---: |
| Reuse direct sampled texture bindings | 48.44 | 47.01 | 17.68 / 18.12 ms | 22.45 / 22.95 ms |
| Check unresolved greater-or-equal acquires on GPUBack | 49.87 | 47.41 | 17.34 / 18.24 ms | 21.90 / 23.18 ms |
| Retain learned preflush marks | 49.87 | 48.90 | 17.34 / 17.43 ms | 21.90 / 22.39 ms |

- `EDEN_NX2_SAMPLED_BINDINGS` reuses resolved views and samplers for direct sampled handles by default. It checks the current handle and the exact TIC/TSC bytes, and falls back on remaps, view invalidation, or images that still need preparation. `EDEN_NX2_SAMPLED_BINDINGS=0` restores full resolves and `EDEN_NX2_SAMPLED_BINDINGS=verify` runs the full path and logs differences. The implementation uses the exact-byte approach in [Lichii's sampled texture memo](https://github.com/zortos293/Lichii/blob/321c257d7f540536bedcdbab07746582b4969ee7/src/video_core/texture_cache/texture_cache.h).
- `EDEN_NX2_DEFER_ACQUIRE=1` parks the waiting channel and checks the value at its original ring position on the back. This measures the cost of deferring the drain with Eglantine's existing writer tracking. [Lichii's QMD view](https://github.com/zortos293/Lichii/pull/1821) additionally reconstructs compute releases on the front and can let the channel proceed immediately when the value is proven.
- `EDEN_NX2_READBACK_STATS=1` measures reactive readback waits. The sampled steady baseline spent 2.1 ms of guest wait and 1.5 ms in synchronous GPU flushes per second. Keeping marks with `EDEN_NX2_PERF_OFF=preflush_aging` reduced the sampled flush time to 0.9 ms per second, with similar frame times. That leaves little room for [Lichii's asynchronous readback](https://github.com/zortos293/Lichii/pull/1028) to recover in this specific scene.

Contiguous packed depth/stencil downloads use a device-local conversion buffer before transfer to host-visible staging memory. Other layouts and GPU-buffer destinations retain their existing conversion path.

The two drafts are opt-in. The timings give priority to reuse that avoids work earlier in draw preparation, such as a write-tracked delta that can skip rereading the descriptor records.

The final OoT verification run logged over 680,000 binding hits with matching view and sampler IDs. Accurate Amberlith with sampled binding reuse enabled matched all 868 reference cases, with 854 passes and the same 14 failures. All 141 targeted unit tests passed, including descriptor-table invalidation and GPU split write tracking.

## Mario Kart World GPU thread split

With GPU accuracy **Low**, Mario Kart World uses the GPU thread split. It is worth about 29% in races: the same Mushroom Cup route measured **38.9 FPS** with the split against **30.2 FPS** on one thread (RTX 4060 Laptop, 1×, Low, Default fences). Crown City free roam measured about 20 FPS either way, so the split costs nothing there.

The split could wedge while free-roam content streamed: the host GPU went idle and the timeline stopped being signalled, which reached the device-loss report. The scheduler's submit path was reachable from threads that do not own it (the fencing and present threads' `Wait` path, and `FlushDeferred` from query waits), so a flush could record its submit closure into a chunk the back had already ended. `Scheduler::Wait` and `FlushDeferred` now ask the owner to submit and wait on the timeline; `IsSubmitted` follows dispatched ticks rather than the allocated tick. A ten-chunk Crown City drive stayed at ~20 FPS with no lost device.

The one-thread fallback tried earlier (`fix/mkw-one-thread`) is not needed: it cost the race gain and did not change warm free-roam throughput.

An explicit submit request wakes GPUBack even with an empty command ring.
Deferred flushes record the tick to wait for before the scheduler advances to
the next command buffer. Waits for ticks already dispatched to the Vulkan
worker skip the wake request, allowing GPUBack to keep batching deferred work.

On the Linux RTX 4060 Laptop GPU, a 780-frame Mario Bros. Circuit replay
measured 19.3 guest presents/s with FIFO and 36.9 with Mailbox. Both runs started
after the race HUD appeared and used docked mode, 1× resolution, Low accuracy,
and the emulated GPU path. The sampled median frame time dropped from 50.6 ms
to 26.1 ms. The Mario Kart World preset recommends Mailbox; surfaces without
Mailbox support use FIFO.

### Mario Bros. Circuit at high refresh rates

The 1.9.0 tests used a Ryzen 7 9800X3D and RTX 4070 SUPER on Linux. On the
emulated Vulkan GPU, handheld mode at 1× produced 1920 × 1080 main passes.
The separate render target selector belongs to VTX-HLE. Use Low GPU accuracy,
Default fences, automatic frame queueing, Immediate VSync, Auto pacing and
no frame generation. These runs used the split GPU thread, warm shader caches,
the experimental dynamic FPS setting and the optional 1.9.0 High Refresh
add-on. Keep the 30 FPS mode off.

For throughput, set the standard speed limit to 400% and count guest presents
over the first ten seconds of acceleration. Start at GO in Mushroom Cup,
50cc Grand Prix. In Time Trial, let the stationary grid settle before starting.
Compare the same route, save, inputs and compiler settings. The Clang 23 builds
used native tuning, ThinLTO and the same profile for both revisions. GCC 16
used Release without LTO. The baseline was `c2856fd730`.

| Scene and compiler | Baseline FPS | Optimized FPS |
| --- | ---: | ---: |
| Grand Prix, GCC | 89.3, 84.1 | 113.3, 110.8 |
| Grand Prix, Clang PGO | 96.3, 93.8 | 134.6, 134.6 |
| Time Trial, GCC | 118.6 | 157.8 |
| Time Trial, Clang PGO | 125.3, 123.2 | 184.8, 181.2 |

At 275% the solo run averaged 165 real presents/s. The race timer advanced
13.71 s over 13.64 s of driving. Check that timer whenever changing patches.
The built-in dynamic FPS setting alone can speed up gameplay. An extended
Grand Prix drive with Smart Steering averaged 136.4 presents/s over 92.57 s.

At 165 FPS the budget is 6.06 ms. Two additional traces over the first eight
seconds of the crowded start measured 5.75 and 5.87 ms per present in GPUBack
replay, plus 0.67 ms each waiting on the Vulkan timeline outside replay.
The reciprocal of these combined costs gives 156 and 153 FPS if every other
gap disappears. These bounds depend on this scene and those costs staying
fixed. Further gains require reducing or overlapping that work. The first
second alone spent 6.29 and 6.39 ms in replay.

For follow-up runs, check mapped buffer uploads against concurrent guest writes.
Both builds reported overlaps, with more flagged in the optimized run.
Split register comparisons matched in 35,521 baseline and 43,073 optimized
checks. Those comparisons do not verify buffer contents.

The Mushroom Cup intro spans 23.70 s of video timestamps. With both timing
patches at 275%, the decoder completed it in 7.22 s before the movie pacing
fix and 23.61 s afterward. The same movie took 10.37 s at 100% with neither
patch before the fix. Compare the first and end-of-stream `nx2:vdecsvc` log
timestamps for the 2560 × 1440 stream. The movie dimensions are independent
of the gameplay render resolution.

For the remaining input issue, press Plus during a race, navigate with the
D-pad, open settings with X, go back with B and resume with A. Check each
transition separately. With both patches the 60 FPS run accepted all 44
presses. At the 165 FPS setting after the movie fix, all six directional
presses worked, but only four of seven Plus presses opened pause, two of
seven B presses returned from settings and four of six A presses resumed.
The built-in patch alone accepted all 42 presses in a separate high-refresh
run, with accelerated gameplay. Check shutdown separately after stopping
and starting the game twice in Qt. One such run reached the forced thread
termination timeout on the second stop.

### Mario Kart World on a Radeon 610M

Target: 60 FPS at 1× resolution on the Ryzen 7 9800X3D's integrated Radeon 610M
(two RDNA2 compute units at 2.2 GHz, shared DDR5-6000), Linux, RADV from Mesa
26.3.2. The settings were Mario Kart World 1.9.0 handheld, 1× (1920 × 1080 main
passes), Low accuracy, Default fences, FXAA and ScaleForce. The scene was the
Mario Bros. Circuit start grid in 50cc Grand Prix with the kart not moving,
measured over two 12-second windows once the field had left. Under load the GPU
stayed 100% busy at 2.2 GHz with memory at 3000 MHz, and `eden-cli` used about
two CPU cores, so these runs measure GPU time.

On this Mesa version RADV's Wayland and X11 presentation crashes on the iGPU;
plain `vkcube --gpu_number 1` crashes too. Lab runs need
`MESA_VK_WSI_DEBUG=buffer`.

| Configuration | FPS |
| --- | ---: |
| FXAA + ScaleForce (before the crop fix) | 28.7, 30.4 |
| ScaleForce, no AA | 33.4, 36.3 |
| Bilinear, no AA | 38.2, 39.7 |
| FXAA + ScaleForce, AA limited to the drawn area | 34.5, 36.4 |
| Bilinear, no AA, `RADV_PERFTEST=pswave32` | 36.4, 38.3 |
| Bilinear, no AA, `RADV_PERFTEST=nggc` | 32.7, 36.9 |
| Bilinear, no AA, 0.5× | 60.0 (game cap, GPU about 70% busy) |

`EDEN_NX2_GPU_PASS_TIMING=1` at 1× without AA (39 FPS) measured per frame:
19.1 ms in render passes, 14.0 ms of which in about 12 passes on the
1920 × 1080 colour and depth targets. It also measured 0.7 ms of game compute,
0.5 ms of texture copies, 2.2 ms of other work outside passes, and 0.45 ms of
presentation. At 0.5× the render passes took 7.8 ms. That splits the 1× pass
time into about 15 ms that scales with pixel count and about 4 ms that does not.
FXAA ran on the whole 3840 × 2160 present image although handheld shows only its
top-left 1920 × 1080. It cost about 4.3 ms a frame, and limiting it to the
drawn area brought presentation from 5.5 to 2.1 ms.

60 FPS at 1× is out of reach on this GPU. The game's own render passes need
19 ms, above the 16.7 ms frame budget, even if every other GPU cost were zero.
For scale, the 610M has 0.56 TFLOPS of FP32 against about 1.7 for the Switch 2
GPU in handheld mode. The work in the remaining 1× frame is the game's
geometry and shading at 1080p. The driver options tried did not reduce it. At
0.5× the same scene reaches the game's 60 FPS cap.

The AMD changes in the Dozer, Orchid and SmileyTatsu forks do not change this.
Dozer's RDNA2 commit (`0570cc2efc`) is already here apart from
`VK_AMD_memory_overallocation_behavior` and a query-copy wait for AMD's own
drivers. Orchid's AMD commits fix shuffle and demote behaviour on AMDVLK and the
Windows driver. SmileyTatsu's are upstream. Their CPU-side work cannot help a
GPU-bound iGPU.

## Tier 3: NVN hot paths (mostly MKW)

- [ ] **Raw-global draws re-check whole mirror pools on every draw.**
  - Where: `nvn_draw_descriptors.cpp:2221-2230` (from `47fc62888e`), plus whole pools pushed to `UploadRanges` at `:2326`.
  - Problem: each check re-snapshots `gpu_dirty` under `dirty_mutex`.
  - Fix:
    - Cache a per-pool "clean" result keyed on `(flight.seq, cpu_write_gen, mirror_raw_write_epoch, gpu_dirty gen)`.
    - Break out of the per-range loop at `:2212` once `need` is true.
  - Status: Verified that the loop exists; the cost is Reported.
- [ ] **Bulk SyncSparse and giant untile wait on the GPU after every 32 MiB chunk.**
  - Where: `nvn_exec.cpp:3151-3320` (the `FlushAndWait` at `:3318`) and `:4052-4190`. A fresh 32 MiB host buffer is also allocated on each call.
  - Fix:
    - Alternate between two persistent staging buffers.
    - Wait only on the signal from two chunks back.
    - Put the final chunk on `flight.keepalive`.
  - Watch for host-visible heap pressure, which is why the flush was added.
  - Status: Verified that `FlushAndWait` is called after every chunk.
- [ ] **`TryCopyMirrorRangeToArena` does costly checks before the cheap one.**
  - Where: `nvn_draw.cpp:2822-2832`.
  - Fix: test `MirrorNeedsUpload` first, and carry its result into `plan.ranges` so `PrepareOutsidePass` doesn't recompute it.
  - Status: Reported.
- [ ] **`MirrorNeedsUpload` re-arms pages one at a time.**
  - Where: `nvn_exec.cpp:1702`. Each page takes `read_trap_mutex` and does one mprotect.
  - Fix: arm contiguous runs in one call.
  - Status: Reported.
- [ ] **O(n²) overlap check in `UploadRanges`.**
  - Where: `nvn_exec.cpp:1898-1915`.
  - Fix: sort by `(pool, begin)` and compare only neighbours.
  - Status: Reported.
- [ ] **Counter-report checks now also run outside passes, including every compute dispatch.**
  - Where: `nvn_draw_descriptors.cpp:2127-2146`. The `reports_begin`/`reports_end` filter mixes offsets from different pools.
  - Fix: keep the bounds per pool.
  - Status: Reported.

## Tier 4: smaller wins

- [x] **CPU block-linear subrect copies.**
  - Software blits and DMA copies move aligned 16-byte runs in either direction
    for pixel sizes that divide 16 bytes. Partial runs still copy per pixel.
- [ ] **Rectangle normalization on every graphics Color2D sample.**
  - Where: `emit_spirv_image.cpp:502-518`, enabled by `runtime_rectangle_sampling = true` in `vk_pipeline_cache.cpp:659` and `:757`.
  - Problem: every sample pays for a size query, a divide and a select.
  - Fix: branch on the push-constant bit, or emit the check only when the texture type is unknown or bindless.
  - Status: Verified.
- [ ] **`use_array_instance_id` in the pipeline key.**
  - Where: `fixed_pipeline_state.h:245`, `vk_pipeline_cache.cpp:1086-1102`, `draw_manager.cpp:127-138`.
  - Problem: the bit flips between the first and later instances, so each pipeline is built twice and the state refresh runs again.
  - Fix: mask it when the vertex shader doesn't read InstanceId, or move it to a push constant.
  - Status: Reported.
- [ ] **Unused key fields.**
  - `default_tessellation_levels` holds raw floats (`fixed_pipeline_state.cpp:280`); use a push or specialization constant.
  - Status: Reported.
- [x] **Unused sample masks split Vulkan graphics pipelines.**
  - Runtime cache keys and keys read from disk ignore the sample mask when both
    color and rasterization use one sample. Mixed-sample draws keep their masks.
- [ ] **Indexed quads with primitive restart run `QuadIndexedPass::Assemble` and then discard its output** in favour of CPU-generated indices.
  - Where: `vk_rasterizer.cpp:1640-1711` and `:1884`.
  - Fix: skip the assembly, or handle restart in `vulkan_quad_indexed.comp`.
  - Status: Reported.
- [ ] **Dynamic states recorded on every draw without change tracking.**
  - `SetDepthClampRangeEXT` at `vk_rasterizer.cpp:4060-4075`.
  - `SetPrimitiveRestartIndexEXT` at `:1329-1347`.
  - Status: Reported.
- [ ] **`AccelerateDMA::BufferCopy` gives up whenever any image overlaps the destination.**
  - Where: `vk_rasterizer.cpp:3997` and `texture_cache.h:2318-2339`.
  - Fix: fall back only for GPU-modified images that the copy does not fully cover.
  - Status: Reported.
- [ ] **Shader passes.**
  - `ValueNumberingPass` runs twice (`maxwell/translate_program.cpp:451`, `:460`), and each run rebuilds the dominator tree and runs `IdentityRemovalPass`. Reuse the tree, reserve the maps, and run `IdentityRemovalPass` once.
  - The trivial-phi fixpoint in `SsaRewritePass` is O(phis²) (`ssa_rewrite_pass.cpp:520-561`); replace it with a worklist.
  - Status: Reported.
- [ ] **JIT: FRSQRTE on the default-accuracy AVX path.**
  - Where: `emit_x64_vector_floating_point.cpp:1761-1771`.
  - Problem: it does `stmxcsr`/`ldmxcsr` on every execution. The F16C fast paths are also disabled whenever FPCR.DN is set.
  - Status: Reported.
- [ ] **Miscellaneous.**
  - Diagnostic mutex plus `std::set` on hot paths (`nvn_draw_descriptors.cpp:2371`, `nvn_exec.cpp:5286`).
  - `shared_ptr` returned by value per dispatch (`shader_cache.cpp:270-290`, `:354-372`).
  - `ComputePipelineLayoutCache::Get` holds its lock while creating layouts (`vk_descriptor_pool.h:104-116`).
  - `NativeProgramKey` hashed three times (`shader_environment.cpp:604`, `:611`, `:632`).
  - The HintCold page walk runs on the render thread (`hle_runtime.cpp:144`).
  - `SetDescriptorSlot` adds and releases a pool ref on unchanged slots (`recorder.cpp:1492`).
  - Status: Reported.

## Order once accuracy work is done

1. Tier 1. Then count runtime pipeline builds before and after, in OoT and MKW.
2. Keep normal page tracking. Revisit GPU-side report comparison if a profile shows material time in pending-report waits.
3. The NVN mirror-pool cache and staging reuse, measured in MKW.
4. Tier 4 as time allows.

## Texture alias and empty-draw skips

`TextureCache::SynchronizeAliases` returns without walking an image's alias list while no alias was modified after that image (`ImageBase::newest_alias_tick`), and direct draws with no vertices, or with no instances outside task/mesh pipelines, are skipped before pipeline, buffer and descriptor setup. `EDEN_NX2_ALIAS_TICK_SKIP=0` and `EDEN_NX2_SKIP_EMPTY_DRAW=0` restore the full paths for A/B runs. On the Donkey Kong Bananza opening tunnel route, the skips raised median game FPS from 22.72 to 24.90 and presents/s by 8.8% over two interleaved trials.


## Fast and delta draws

Draws that follow a draw of the same pipeline with only light changes in between keep the previous draw's views, samplers and texture-buffer bindings while resolving every buffer again; everything else bumps a serial and takes the full path. `EDEN_NX2_FAST_DRAW=0` restores full resolves for A/B runs and `EDEN_NX2_FAST_DRAW_VERIFY=1` resolves delta candidates in full and reports pipeline/view/sampler mismatches. On the Donkey Kong Bananza opening tunnel route, the verify run checked 430,189 draws with zero pipeline, view or sampler mismatches.

The fast-draw parameter table covers registers that are dynamic state on the active device (extended dynamic state, vertex-input dynamic state and, when enabled, extended dynamic state 3 blend/enable states) and viewport, scissor, blend-color, line-width, stencil-reference and query state. Vertex attribute changes keep the serial only while the constant flag and type class stay compatible. Native mesh pipelines take delta draws, while emulated mesh pipelines keep the mesh blocker. Pipelines whose sampled bindings come from handle programs, including storage-backed handle programs, re-evaluate each handle program against the current cbuf and memory inputs and reuse the delta draw while its handle result stays the same; direct handle words are rechecked in host memory. `EDEN_NX2_FAST_DRAW_STATS=1` logs per-second fast-draw totals and the methods that broke the reusable draw every ten seconds without enabling the profiler.

`EDEN_NX2_GPU_PROFILE=1` or `full` keeps the original profiling mode that disables fast paths; any other value such as `EDEN_NX2_GPU_PROFILE=light` collects the same per-zone counters and reports while keeping the production fast paths enabled.

Sampled-binding reuse now keys on descriptor-table refreshes and validates each entry's table bound id, TIC/TSC bytes and view, so deleting unrelated images or re-resolving descriptors no longer discards reusable bindings; reuse also refreshes each image's LRU mark. Buffer bind memos persist across frames until the buffer, mapping serial, memory epoch or tracked region changes, while usage tracking still refreshes on each submit tick. Uniform-bank checks remember their result per `(stage, slot, bank)` within a frame. Maxwell state runs read a packed dirty-flag pair table, update dirty words locally, and constant-buffer runs apply the same flag updates while replaying batched words. `EDEN_NX2_GPU_PROFILE=light` additionally reports Maxwell state-run time, buffer-update sub-zones and sampled-memo miss reasons.

## DMA writes that cover a whole tiled surface

When a multi-line Maxwell DMA copy from pitch-linear memory covers every pixel
of a single-layer, block-linear destination, `MaxwellDMA::CopyPitchToBlockLinear`
swizzles the data into a write-only destination span (or a scratch buffer when
the destination is not one host span) and invalidates the old image, instead
of reading and flushing the existing GPU-written destination first. The old
read could download a whole GPU texture before overwriting it. On the Donkey
Kong Bananza opening tunnel route this raised median game FPS from 27.89 to
43.51 and presents/s from 27.79 to 43.90 in an interleaved run.

## Smart BC classification of single-plane ASTC blocks

`Tegra::Texture::ASTC::ClassifyChannels` checks each ASTC block's endpoint modes to choose the smallest stand-in format. Single-partition blocks only depend on the low 17 block bits, so the classifier now looks them up in a per-block-size table and keeps the bit-level path for multi-partition, dual-plane and error blocks. On the Ocarina of Time Hyrule Field route, the first smart BC scan window dropped from 1.96 s to 1.48 s, and a single run raised presents/s from 18.42 to 19.43 and lowered route elapsed from 16.10 s to 15.35 s.

## Page-tracked texture uploads skip coherency hashing

`UploadStorage` hashes the whole guest image and samples 256 lines so later checks can tell whether the CPU changed it. When the page tracker covers the upload range, the storage is registered and its pages are armed before the upload, so the initial hash and sample are redundant: the generation baseline already marks the uploaded bytes, and any later CPU write breaks that trust. The storage records this state instead of hashing; a check that loses trust forces one conservative upload. On the Ocarina of Time Hyrule Field route this removed the upload log's `hash` time for the tracked textures (smart BC scan: about 2.6 s of hashing before, 0 after). The nvn memory coherency tests pass.

## NVN buffer span tracking

`Recorder::BufferInitialize` and `BufferFinalize` used chunk vectors and removed a finalised buffer by scanning every span in each covered chunk under the recorder span lock. During Ocarina of Time Hyrule Field streaming, emulated CPU cores freed and recreated buffers in parallel and stopped in `BufferFinalize`/`BufferInitialize` on that lock for most of the route. Chunk spans and large spans are now keyed by buffer serial, so finalisation erases in O(1) without scanning the chunk. On the OOT Hyrule Field route, HLE presents/s rose from 25.00 to 29.34 and median game FPS from 27.54 to 33.74 (route elapsed 130.6 s to 127.2 s).

## NVN mesh-task indirect conversion inside the pass

`DrawContext::DrawMeshTasksIndirect` used to end the draw pass and run the compute mesh-indirect converter whenever a draw needed converted task parameters. `MeshIndirectGpu::RecordGraphicsConvert` now records a discarded point-list vertex draw inside the open render pass, writing the converted commands and draw parameters before the mesh-task draw. The compute path remains for draws with no open render pass or with debug tracing enabled. The converter is keyed by render pass, colour attachment count and sample count; the new unit test `NVN mesh indirect: in-pass graphics conversion writes commands and parameters` checks command and parameter output, and the OOT Hyrule Field route render-pass break count roughly halved with a visually unchanged scene.

## NVN scaled and format-converted texture copies

`Recorder::CopyTextureToTexture` clamped copies to the source region size, ignored differing destination region sizes, and selected blit/copy formats from each storage image rather than the texture's view format. Kirby Air Riders' character-select background is a 2048x1152 -> 2560x1440 `LINEAR_FILTER_BIT` copy between RGB10A2 texture views over an RGBA8 storage image, so it left the destination's right and bottom edges unwritten and read the source as the wrong format. The recorder now blits same-format regions and uses the compute shader `nvn_scaled_copy.comp` when a texture view format differs from its storage format or from the other texture, sampling the source view into a storage view of the destination with linear or nearest filtering and relaxing image format lists first. Tests cover upscaling, an offset partial destination region, downscaling, cross-format conversion and a view-format override over shared storage; the Kirby VTX-HLE character-select capture's pure-white fraction fell from 0.285 to 0.040 (emulated 0.044) and its background matches the emulated GPU capture.
