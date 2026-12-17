# Recorder, command stream, and queue sync

## Source paths

- `src/video_core/nvn/record.h`, `recorder.h`, `recorder_impl.h`,
  `recorder.cpp`, `recorder_commands.cpp`
- `src/video_core/nvn/sink.h`, `sink_gate.cpp`, `sink_gate.h`
- `src/video_core/nvn/queue_sync.cpp`, `queue_sync.h`
- `src/video_core/renderer_vulkan/nvn/nvn_command_stream.cpp`,
  `nvn_command_stream.h` for the replay-side command stream batched by the
  recorder; the recorder-side record contract is `record.h`
- `src/video_core/nvn/uniform_snapshot.cpp`, `uniform_snapshot.h`
- `src/video_core/nvn/guest_memory.h`, `guest_layouts.h`, `state_layouts.h`,
  `nvn_types.h`, `nvn_enums.inc`, `nvn_functions.inc`,
  `nvn_signatures.inc`, `timestamp_mode.cpp`, `timestamp_mode.h`
- `src/video_core/nvn/tools/gen_nvn_functions.py`
- `src/core/hle/nvn/hle_runtime.cpp` for boot lifetime around the recorder and
  sink gate

## Behavior and risk

The recorder turns HLE calls and guest command lists into an ordered,
serial-tagged record stream. It owns copied command data, object lifetimes,
deferred handle reads, descriptor snapshots, synthetic lists, program bytecode
deduplication and completion actions. `SinkGate` detaches the recorder from the
renderer during shutdown so a guest thread inside a call cannot reach destroyed
Vulkan state. `StreamScheduler` in `queue_sync.*` models NVN queue streams,
events, waits, CPU signals, park/release timeouts and present ordering without
requiring Vulkan.

Risk is in lifetime and ordering: stale serials after boot, a finalized object
being destroyed while a record references it, data not copied at record time,
queue FIFOs being reordered, waits naming unfenced segments, timeout release
hiding an unsatisfied wait, descriptor snapshots recycled while live, and
uniform snapshot ranges crossing GPU writes. A record or queue-sync error can
surface as a later replay crash, hang or stale pixels.

## Tests, tags, and files

- `src/tests/nvn/recorder.cpp`: mostly `[nvn]`, with focused tags
  `[nvn][recorder]`, `[nvn][mkw]`, `[nvn][nvn-scalar]`,
  `[nvn][nvn-bind-arrays]`, `[nvn][nvn-word-recycle]`. Covers object tags and
  serials, descriptor snapshots, recording sequences, copied data, nested
  lists, re-recording, object lifetime, synthetic lists, deferred handles,
  completion order, present order, stale objects, ClearTexture masks, buffer
  spans, texture/sampler retention, duplicate program bytecode and expanded
  command storage.
- `src/tests/nvn/queue_sync.cpp`: `[nvn]` wait modes, model signals, CPU
  changes, guest word reads, DK two-queue ping-pong, pump-order independence,
  submission order rules, blocked queue isolation, timeout progress, release
  order, later signals, EQUAL/ADD waits, present behind blocked submission and
  Clear.
- `src/tests/nvn/command_stream.cpp`: `[nvn][nvn-encode]` command stream
  payload ownership and draining before direct calls.
- `src/tests/nvn/uniform_snapshot.cpp`: `[nvn]` and `[nvn][nvn-uniform]` bytes
  of submit calls, merging per pool, nested lists, off-by-default behavior,
  sorted bindings around GPU writes, duplicate bindings, stale slots, reuse,
  page eligibility and peek/rearm.
- `src/tests/nvn/lifecycle.cpp`: `[nvn][lifecycle]` spans the recorder, sink
  gate and runtime across boots and renderer destruction.
- `src/tests/nvn/types.cpp`: `[nvn]` shared opaque/plain/guest layout and enum
  contract used by the recorder and HLE.

## Runnable commands

```sh
ninja -C build -j"$(nproc)" tests
./build/bin/tests "[nvn][recorder]"
./build/bin/tests "[nvn][nvn-encode]"
./build/bin/tests "[nvn][nvn-uniform]"
./build/bin/tests "[nvn][mkw]"
./build/bin/tests "[nvn][lifecycle]"
./build/bin/tests "[nvn][nvn-scalar]"
./build/bin/tests "[nvn]"
```

## Fixtures and prerequisites

Recorder and queue-sync tests are CPU tests with fake guest memory and fake
sinks; they do not require Vulkan. `types.cpp` includes an optional names.txt
check that skips without `EDEN_NVN_NAMES`. Tests that inspect environment
values in test-local setup or read them from the process; check the test
source before adding diagnostic environment flags to a run.

## OS and platform notes

The recorder itself is portable C++. The test executable owns a private
per-process shader-cache directory and clears `EDEN_NX2_NVN_CACHE_DIR` for the
process, so a normal run does not write the user's shader cache. On Windows the
same isolation uses `_putenv_s`; on Unix it uses `unsetenv`. A killed process can
leave a private temporary directory under the system temp directory. Android
app builds do not build the desktop `tests` target.

## GPU, vendor, and capability notes

No GPU vendor or Vulkan capability is required by the pure recorder and queue
model tests. `CommandStream` and uniform snapshot tests exercise structures
later consumed by the Vulkan replay; a contract change should also run the
nearest draw/compute tag.

## Known gaps

- Queue sync tests model waits and timeouts but do not replace a live game
  scheduler run or Vulkan validation on a device.
- Uniform snapshot tests cover the snapshot component, not every Vulkan upload
  interaction; pair them with `[nvn][compute]` and draw tests.
- The hidden `[.compute-census]` and coverage tests are in the compute feature,
  not this recorder suite.
- There is no per-platform CI test report in this map; record actual results
  with each run.

## Evidence

Keep `test.log`, `environment.txt`, `command.txt` and `exit-code` from the
wrapper for a run. For recorder lifetime changes include the lifecycle test
names and, for ordering changes, the queue-sync case that exercises the
specific wait or ping-pong pattern. Do not call a skipped names.txt check a pass.
