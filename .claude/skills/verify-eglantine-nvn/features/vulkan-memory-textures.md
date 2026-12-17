# Vulkan replay: memory pools, textures, sparse, formats

## Source paths

- Resources and storage: `src/video_core/renderer_vulkan/nvn/nvn_resources.cpp`,
  `nvn_storage.cpp`, `nvn_storage_pressure.h`, `nvn_upload.cpp`,
  `nvn_upload.h`, `nvn_host_import.cpp`, `nvn_host_import.h`,
  `nvn_pool_mirror.cpp`, `nvn_pool_mirror.h`, `nvn_write_back.cpp`,
  `nvn_write_back.h`, `nvn_alias_gpu.cpp`, `nvn_gpu_writes.h`,
  `nvn_backing_log.h`, `nvn_line_guard.cpp`, `nvn_line_guard.h`
- Texture formats and layouts: `nvn_texture_layout.cpp`,
  `nvn_texture_layout.h`, `nvn_format.cpp`, `nvn_format.h`,
  `nvn_untile_gpu.cpp`, `nvn_untile_gpu.h`, `nvn_untile_staging.h`,
  `nvn_astc_gpu.cpp`, `nvn_astc_gpu.h`, `nvn_bc_encode.cpp`,
  `nvn_bc_encode.h`, `nvn_sampler_aniso.h`
- Sparse and virtual memory: `nvn_sparse.cpp`, `nvn_sparse.h`,
  `nvn_sparse_layout.cpp`, `nvn_sparse_layout.h`, `nvn_sparse_writes.h`
- Uniform snapshot replay: `nvn_uniform_snapshot.cpp`,
  `nvn_uniform_snapshot.h`, `src/video_core/nvn/uniform_snapshot.*`
- Shared guest memory and layouts: `src/video_core/nvn/guest_memory.h`,
  `guest_layouts.h`, `state_layouts.h`, `records` in `src/video_core/nvn/`
- Context integration: `nvn_context.cpp`, `nvn_exec.cpp`, `DESIGN.md`
  sections on memory pools, mirrors, textures, virtual pools and write-back

## Behavior and risk

Replay allocates host images and buffers over guest pools, imports host memory
where supported, uses mirrors or shadows where not, tracks dirty pages and
line ranges, keeps CPU/GPU visibility, merges write-back, manages texture
layouts and untile/BC/ASTC conversion, handles sparse residency and maps,
validates virtual pools and storage budgets, and formats/discards stale GPU
writes. This is the highest-risk area for silent data corruption: a wrong
page range, mirror invalidation, write-back merge, block layout, image format
mapping, ASTC/BC block edge rule, sparse tile layout or storage alias can
produce correct-looking commands with wrong pixels or hangs.

## Tests, tags, and files

- `src/tests/nvn/vulkan.cpp`: `[nvn]` texture layout and format mapping (CPU),
  resident pages, clear+copy, cross-queue fence wait, host pointer import
  probe, GPU-only pool bytes, background pool bytes, queue ordering, fence
  release, DK event ping-pong, never-signalled timeout, CPU signal, unfinished
  GPU write tracking, device loss, context churn, linear texture write-back and
  queue-finish progress. Tags include `[nvn][import]` and
  `[nvn][queue-finish-progress]`.
- `src/tests/nvn/memory.cpp`: mostly `[nvn]` with focused tags
  `[nvn][memory]`, `[nvn][mirror]`, `[nvn][mkw]`, `[nvn][alias]`,
  `[nvn][sparse]`, `[nvn][nvn-views]`, `[nvn][nvn-storage-pressure]`,
  `[nvn][nvn-pool-reuse]`, `[nvn][nvn-sparse-bind-async]`,
  `[nvn][staging-reuse]`, `[nvn][dcc]`, `[nvn][clear]`, `[nvn][cold-hint]`,
  `[nvn][pool]`, `[nvn][rescale]`, `[nvn][screenshot]`, hidden
  `[.vram-stress]` and `[.mkw-filter-capture]`. Covers write overlaps, storage
  trim, staging, block-linear unswizzle, mip/layer ranges, ASTC/BC upload
  decode, CPU/GPU visibility, host writes, sparse residency, aliases and
  mirror paths.
- `src/tests/nvn/astc_bc.cpp`: `[nvn]` and `[nvn][nvn-bc-mips]` GPU ASTC
  stand-in, BC format rules, block edges, mip tails, encoding/decoding on GPU,
  smart BC classifier, BC4/BC5 swizzles and optional encoder base SPIR-V case.
  GPU cases skip without a Vulkan device, ASTC decoder, BC encoder/BC7/BC4/BC5
  support, or `EDEN_TEST_BC_ENCODER_BASE_SPV`.
- `src/tests/nvn/astc_gpu.cpp`: `[nvn]` GPU ASTC decoder block-linear decode;
  skips `no Vulkan device` or `the device cannot run the GPU ASTC decoder`.
- `src/tests/nvn/sparse_layout.cpp`: `[nvn][sparse]` and
  `[nvn][mkw][sparse]` row batching, tile size, single-aspect depth tiling,
  tiled levels and mip tail, storage mapping, MKW BC6H sparse layout, edge
  tiles, decode equivalence, transcoded formats, remap and CPU write marks.
- `src/tests/nvn/untile_gpu.cpp`: `[nvn][untile-staging]` staging wait/limit,
  page checks and bounds.
- `src/tests/nvn/write_back.cpp`: `[nvn]` write-back word merge, CPU write
  during shadow, unaligned ends, CPU/GPU merge equivalence, GPU merge path;
  hidden `[.write-back-bench]`.
- `src/tests/nvn/pool_mirror.cpp`: `[nvn]`, `[nvn][pool_mirror]`,
  `[nvn][mirror-prefetch]` page ownership, invalidation, clamping, vertex
  coverage line, prefetch selection and ordering.
- `src/tests/nvn/line_guard.cpp`: `[nvn][line_guard]` exact/merge transitions,
  replay thread touch, timeout fallback, touched-page cap and whole-word runs.
- `src/tests/nvn/backing_log.cpp`: `[nvn][backing]` overlay and pool range
  classification.
- `src/tests/nvn/gpu_writes.cpp`: `[nvn][gpu-writes]` newest unfinished
  overlapping writer.
- `src/tests/nvn/compute_vulkan.cpp` mirror/storage/raw-global/alias cases
  tagged `[nvn][compute]`, `[alias]`, `[mirror]`, `[mirror-owned]`, `[mkw]`,
  `[mkw-vram]`, `[inline]`, `[attachment-load]`, `[raw]`,
  `[pipeline-lookahead]`, `[uniform-snapshot]`; cross-reference compute file.

## Runnable commands

```sh
ninja -C build -j"$(nproc)" tests
./build/bin/tests "[nvn][memory]"
./build/bin/tests "[nvn][mirror]"
./build/bin/tests "[nvn][sparse]"
./build/bin/tests "[nvn][nvn-bc-mips]"
./build/bin/tests "[nvn][line_guard]"
./build/bin/tests "[nvn][pool_mirror]"
./build/bin/tests "[nvn][untile-staging]"
./build/bin/tests "[nvn][backing]"
./build/bin/tests "[nvn][gpu-writes]"
./build/bin/tests "[nvn]"
```

## Fixtures and prerequisites

CPU layout, format mapping, sparse layout calculations, write-back merge,
pool mirror page bookkeeping and line-guard logic run without a GPU. GPU cases
skip with `SKIP("no Vulkan device")` when headless Vulkan creation fails.
Further gates include:

- Sparse residency images (`no sparse residency images`), sparse graphics
  queue (`requires a sparse graphics queue`) and native BC6H sparse residency.
- Push descriptors (`the device has no push descriptors`) in `write_back.cpp`.
- Host external memory import (`raw-global storage mirroring requires
  host-imported guest pools`, `storage VRAM entries require host-imported guest
  pools`, `split raw imports unavailable`, `device could not import split
  runs`).
- Alias transfer shader (`no alias transfer shader on this device`) and
  conditional rendering (`VK_EXT_conditional_rendering is not available`).
- ASTC/BC encoders and native format support (`the device cannot run the GPU
  ASTC decoder`, `the BC7 encoder`, `the BC encoder`, `the BC encoder into
  BC4/BC5`, `the device has no native BC4 images...`).
- `EDEN_TEST_BC_ENCODER_BASE_SPV` for the optional encoder comparison, and
  `EDEN_NX2_TEST_FILTER_INPUT_RGBA`/`EDEN_NX2_TEST_FILTER_OUTPUT` for the
  filter capture test.

## OS and platform notes

Host memory import has Linux and Windows implementations in
`nvn_host_import.cpp`; its availability differs on macOS/MoltenVK and on
sandboxed or software devices. `vulkan.cpp` has `_WIN32` branches for memory
probes. Sparse/BC/ASTC support varies by OS and GPU driver. Android does not
build the desktop `tests` target. Use `clang-cl` for Windows release builds
per `docs/Build.mdx`.

## GPU, vendor, and capability notes

- NVIDIA proprietary/NVK, AMD proprietary/RADV and Intel proprietary/Mesa:
  native BC formats, sparse, push descriptors and external memory host vary by
  driver and device; read the individual SKIP line.
- Apple/Metal through MoltenVK: no mesh extension; host import, sparse and
  native BC support depend on MoltenVK/device; expect more skips.
- Software Vulkan: CPU-side format and layout tests should run; GPU encoder,
  sparse, native BC4 and imported-pool cases commonly skip.
- ASTC/BC stand-in tests distinguish CPU decode and GPU encode; a device can
  run one and skip the other.
- `memory.cpp` includes stress and benchmark-style hidden tests; do not run
  them as part of the default public tag unless intended.

## Coverage status

| Module | Status | Missing | Next test |
| --- | --- | --- | --- |
| `nvn_sampler_aniso.h` | `cpu-only` | `src/tests/nvn/sampler_aniso.cpp`, `[nvn][sampler-aniso]`: boost steps, power-of-two boost, acceptance rules, device-limit clamp, steps key, view formats | A replay test that a boosted sampler reaches `VkSamplerCreateInfo` |
| `nvn_sparse_writes.h` | `cpu-only` | `src/tests/nvn/sparse_writes.cpp`, `[nvn][sparse-writes]`: partial overlaps, exclusive ends, overflow rejection, long-run index, re-index, brute-force reference | None needed beyond sparse replay tests |
| Chunked pool imports (`vulkan.cpp:923`) | `broken` with `EDEN_NX2_NVN_HLE=1` | With all three pools imported, `DescribeState()` lacks `imports(n/ms/MB)=1/` | Find whether chunked imports regressed or the state string changed |
| `nvn memory: compressed textures upload and copy without unsupported ops` (`memory.cpp:2214`) | `broken` with `EDEN_NX2_NVN_HLE=1` | Decode-byte expectation fails on NVIDIA when buffer device address is on | Check the ASTC decode path with HLE device features |
| `MKW BC3: large atlas residency fits a constrained device heap` (`memory.cpp`) | `broken` on a busy desktop | Fails when other processes hold VRAM: on an RTX 4070 SUPER with 5 GiB in use the budget is 6736 MiB and 778 units starve | Make the test size its atlas from the reported budget, or skip with the budget in the reason |
| Pools, mirrors, write-back, textures, ASTC/BC, untile, sparse | `verified` on the device that ran them; `skipped` without sparse residency, native BCn or encoder support | Only `devices[0]` runs | Run on every local device; record sparse and BCn capability per device |

## Known gaps

- `DESIGN.md` open items include unverified packed format bit orders and some
  layer/region behavior; verify against current source before relying on them.
- External memory host import and sparse residency are capability-dependent;
  a passing run on one vendor does not cover another.
- ASTC/BC encoder tests can skip while CPU fallback tests pass; report both.
- GPU mirror/write-back tests use headless single-device contexts and do not
  replace bounded game visual checks for every title.
- Hidden stress/bench/filter tests are opt-in and not part of the public
  `[nvn]` filter result.

## Evidence

Keep the focused tag log, Catch2 summary and each SKIP line. For memory or
texture changes record whether the device supported external memory host,
sparse residency, BCn, ASTC decoder/encoder and push descriptors. Include
device/driver lines from the doctor or `vulkaninfo`; do not report a skipped
GPU case as passed. Keep evidence outside the repository.
