# ScarletNX CPU backend

Eglantine optionally builds the [ScarletNX](https://github.com/scarletnx/ScarletNX) CPU
recompiler library. It does not use ScarletNX's kernel, services or graphics runtime.
The dependency is GPL-3.0-or-later and pinned in `CMakeModules/ScarletNX.cmake`.

Enable it at configure time with `-DENABLE_SCARLETNX=ON`. Native build targets
are Linux and Windows (MinGW UCRT) on x86-64 and ARM64, Windows (MSVC) and FreeBSD on x86-64
and macOS on ARM64. Use Clang and GNU `patch` (`gpatch` on BSD or macOS).
Only native, single-architecture builds are configured. Look for
`Using ScarletNX for process ? (native Sail)` in the log.

The library selects its native code generator through `SNX_RECOMPILER_FLAG_NATIVE`.
The guest stays AArch64 across hosts. The embedding adapts OS fault contexts
to read, write and execute access kinds. It never retries an unknown access.
Linux ARM64 needs a 4 KiB page configuration for normal fastmem. The optional
in-process ELF loader is restricted to Linux x86-64. Windows uses COFF on
both architectures. The additional recovery of repeated, protected x86 MOV
stores applies only to Windows x86-64.

Then select **ScarletNX (Experimental)** in the CPU settings and disable
**Enable Reactive Flushing** in the graphics settings for that profile, or add
this to the CLI configuration:

```ini
[Cpu]
cpu_backend=2
cpu_backend\default=false

[Renderer]
use_reactive_flushing=false
use_reactive_flushing\default=false
```

Enabling the build option preserves the platform's default CPU backend. Only AArch64
applications with multicore CPU emulation and fastmem enabled can use it.
A32, single-core, debugger, no-fastmem, and reactive-flushing sessions fall back
to Dynarmic without changing any settings. With reactive flushing disabled,
Eglantine uses targeted read traps for GPU writes. Leave `EDEN_NX2_NO_REACTIVE`
and `EDEN_NX2_READ_TRAPS` unset.

`sail-fastmem.patch` confines generated memory accesses to Eglantine's reserved guest
address space and lets Eglantine provide the guest timer frequency. It also
matches Dynarmic's identity semantics for PAuth hints, register PAC/AUT/XPAC,
and authenticated returns, as well as its deterministic masked XOR for `PACGA`.
The register and return forms still require PAuth support in the guest profile.
Instructions Sail cannot lower raise an undefined-instruction exception.

On ARM64, `sail-arm64.patch` applies the same address confinement to ordinary
and atomic accesses. Store-exclusive checks compare the original guest address
with the exclusive monitor before writing through the confined offset.

On Windows x86-64, `sail-msvc.patch` lets MSVC read the C++ embedding interface.
Clang still builds the recompiler archive with the matching runtime and ABI.

On Windows, `sail-win64.patch` uses ScarletNX's Win64 COFF loader. Modules
share the runtime helpers in a process-local code arena and keep their own
symbols private. The cache stores packed objects (`.coff.objs`). No per-module
DLL is needed. The loader and RX backing switches below apply only to Linux x86-64.

On Unix hosts, incremental JIT modules are loaded from uniquely named files in private
temporary directories. The loader unlinks each file after loading it, so
retaining compiled code doesn't retain a file descriptor. This adds temporary
filesystem work on JIT misses. `TMPDIR` (default `/tmp`) must allow executable
mappings.

## Boot profiling

Set `EDEN_SCARLETNX_PROFILE=1` for a ScarletNX run. `Core.ARM` emits cumulative
`ScarletNX profile` summaries every 4,096 completed resolves and at normal CPU
teardown. No addresses, code, or other guest data are included in these summaries.
Use consecutive summaries with log timestamps or visible boot milestones to
measure throughput over an interval. A forced kill can lose the final interval.

For a cold-cache A/B comparison on the same binary, leave
`EDEN_SCARLETNX_JIT_BUDGET` unset for the 2,048-instruction baseline and set it to
`8192` for the treatment. The accepted decimal range is 2048–8192; invalid
values warn and use the baseline. The threshold controls whether discovery
starts the next queued function within the existing code snapshot. The last
function can take the module beyond the threshold. The profile logs the
effective budget.

For the separate loader A/B, leave the budget unset in both runs. Set
`EDEN_SCARLETNX_INPROCESS_LOADER=1` only for the treatment. On Linux x86-64,
newly linked incremental modules can bypass `dlopen`. The loader accepts only
internal linker metadata, and it uses anonymous mappings finalized as R, RX
and RW without an executable/writable alias. It does not load cached files.
Opted-in incremental loads require a verified host personality without
`READ_IMPLIES_EXEC`, even on a cache hit. With that policy verified, cache
hits still use `dlopen`. A fresh rejection fails compilation without
retrying the image or writing it to the cache. Both loader paths accept the
descriptor before saving a linked module.
Anonymous executable pages are not registered with the dynamic loader and
may change RSS and swap behavior; measure both alongside boot time.
When this loader is enabled, fresh native modules link only the runtime
helpers and data they reference, including dependencies between helpers.
Set `EDEN_SCARLETNX_PRUNE_HELPERS=0` to compare against full helper copies.
The in-memory native object cache is disabled: published modules already hold
executable copies, and linked modules can still be looked up on disk. Set
`EDEN_SCARLETNX_UNIT_CACHE=1` to restore ScarletNX's upstream object cache
for comparison. `EDEN_SCARLETNX_PROFILE=1` reports its retained bytes and hits.

Before the first NVN HLE call, each core can remember 256 positive module lookups.
This cache starts enabled on Windows and disabled on Linux. The existing
`EDEN_SCARLETNX_DISPATCH_CACHE` override controls that initial state.

On the first NVN HLE call, each core automatically expands its local cache and
uses the process-wide table for calls between application code and SDK thunks.
The table covers the range from the process entry point through the thunk code,
up to 128 MiB of guest addresses. Code outside that range continues through
the library's module tables. Invalidation clears the affected lookup windows
before retiring modules. Per-core hits reload the module slot and check the
generation to detect concurrent invalidation.

For the RX backing A/B, enable in-process loading and
leave the budget unset in both runs. Set `EDEN_SCARLETNX_FILE_RX=1` only for
treatment. Fresh incremental text then maps from unnamed private inodes in
`scarletnx-sail` under Eglantine's cache directory. Place that directory
on a trusted, actually disk-backed ext4, XFS, Btrfs or F2FS mount that allows
executable mappings. The loader refuses tmpfs and other unsupported filesystems,
symlinked cache directories, and directories writable by another group or user.
Read-only executable mappings retain no file descriptor and can be attributed
by inode in `/proc/<pid>/maps`. Constants and writable data stay anonymous.
Cache hits still use the existing loader. A fresh RX backing failure fails the
compile rather than retrying or caching the image.

- Stage fields are `calls/successes/wall_ms/bytes`. A dispatch miss here is a
  generated-code lookup that reached the host resolver callback after its
  interrupt check. It may hit a published module, find a failed entry, or
  request a resolve. A resolve may finish without compiling, for example when
  another core published the entry while it waited.
- Resolve timings are nonoverlapping stages within a call. `snapshot` includes
  allocation plus the guest-memory copy; its bytes are requested. `publish`
  includes acquiring the module-table lock. `library` covers the full library
  call. `resolve_other` accounts for the rest, including cleanup. The totals
  sum host wall time across calls and cores, **not** elapsed boot time. In
  particular, `compile_lock_wait` on one core can overlap `library` on another.
- A `cache_lookup` success means a linked module was accepted, not just that
  its file existed. Lookup includes hashing, `cache_read`, and any
  `cache_image_load`. Both `cache_image_load` and `image_load` (new modules)
  include `image_write` and `dlopen` on the file loader path. `native_units`
  times the whole work queue; `native_metadata` covers descriptor generation.
  Reads report bytes returned; writes report requested bytes, with their
  successes counted separately. Writes are not a measure of physical disk I/O.
  `inprocess_load` counts attempts and successes; the difference counts
  rejected fresh images. A policy rejection before cache lookup does not
  start a load attempt. `inprocess_load` is included in `image_load`. Its `inprocess_map` child
  covers validation, copy, relocations and protections; its byte field is
  mapped size. `inprocess_descriptor` covers checking the private
  descriptor and building dispatch.
  For disk RX, `rx_file_write` includes making the unnamed file, writing and
  waiting for data writeback, and closing the writer. `rx_file_map` covers the
  read-only mapping and closing the reader. Both are counted inside
  `inprocess_map`; their bytes are requested text bytes and rounded RX bytes,
  respectively.
- The exclusive line subtracts immediate children from inclusive library
  stages, `library_other` is the time inside the library outside the listed
  top-level stages, and `image_load_both` combines the two loader paths before
  subtracting their writes, `dlopen` and `inprocess_load`. Do not sum parents
  with their children.
  Dispatch counters can include work that has not finished resolving yet.
