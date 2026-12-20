---
name: benchmark-checklist
description: "Vet an Eglantine performance measurement before reporting or acting on it: limiter, tuning parity, limits, errors, repeatability, end-to-end relevance, and whether the work actually ran."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Benchmark checklist

Use when producing or reviewing a speedup, regression, frame-time change, or
configuration comparison. For a quick ballpark the user requested, say it is
one run and still check errors and whether the work ran; skip the rest unless
the number looks wrong.

## Before running

- Write the claim you expect to report in one sentence: metric, baseline,
  treatment, workload, and condition.
- Read the harness, script, or benchmark page. Know what it times, counts, and
  ignores. Relevant references: `docs/nx2/benchmarks.mdx`, `tools/nx2/`,
  `docs/performance/`, and the lab workflow in `nx2-lab-automation`.
- Use release builds for performance claims. Match options, GPU accuracy, async
  shaders, shader cache state, resolution, save/route, and environment between
  sides. Record the commit, build flavour, GPU/driver, and key settings.
- Check machine load and whether a game is using the same route and scene.
- Bound every emulator run with `--max-seconds` and stop it with `lab_ctl stop`.
  Never start or stop an emulator the user launched.

## Ask these questions

1. **Why not double?** Name the limiter with evidence: CPU per process, GPU
   utilization, fence wait, shader compile time, memory pressure, I/O, or the
   harness. A guess from reading code is not a limiter.
2. **Was each side tuned?** Both sides run release builds with production flags
   and matching settings. If a setting bounds one side, fix it before selecting
   a winner.
3. **Does it break a limit?** Compare bytes and operations per second with
   memory, bandwidth, and core counts. A change must be able to move the metric.
4. **Did it error?** Count failures, invalid frames, crashes, rejected shaders,
   and skipped work; validate output, not just presence.
5. **Does it reproduce?** Run each side at least five times, alternating, with
   warmup handled the same way. Report median and range; if the spread is larger
   than the difference, say no measurable difference.
6. **Does it matter?** Measure the end-to-end user-visible task next to a micro
   result. A helper taking 1% of a frame can change the frame by at most 1%.
7. **Did it happen?** Confirm the work ran inside the timed region: the frame
   or command reached the path, the GPU/CPU actually executed it, and the result
   was consumed rather than skipped, cached, or compiled away.

## Report

Lead with the verdict: faster, slower, no measurable difference, or
inconclusive. Give the number with units, run count, range, and limiter. For
example: "median 41 ms to 33 ms over 7 alternating runs per side, bound by JSON
parsing on one core." Call a result inconclusive when the limiter is unknown,
a side was untuned, or errors/work could not be checked. Keep a PR description
to one primary number and put runs and logs in a linked artifact. Apply `unslop`.
