---
name: blast-radius
description: "Find what an Eglantine change could break elsewhere, prove the one safety fact by running real code, and report risks, cleared cases, and the cheapest repro before merge."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Blast radius

Use for "what could this break?", a small diff you do not trust, or a change
with effects outside its files. Listing callers is not the job; find the
breakage a grep will not show and prove the fact the change depends on.

## 1. Read the change

Read the diff, added/changed/deleted symbols, linked issues, and what behavior
changed even where the diff does not spell it out. Check commits and PR context
for intended constraints.

## 2. Find the one safety fact

Most risky-looking changes are safe because of one fact, such as "this path only
touches zero-initialized pages" or "the value is validated before the cast".
Find that fact and spend your time proving it. Do not produce a long list of
maybes.

## 3. Look where grep stops

Trace what a symbol search misses:

- Cross-platform code: Linux, Windows, macOS, Android, and non-MSVC builds.
- CMake options and generated files that change compilation or packaging.
- Guest ABI/protocol formats, alignment, endianness, and size assertions.
- Shaders, lowering, and both emulated-GPU and NVN replay paths.
- Save/NUP/archive formats, extraction boundaries, and atomic file writes.
- Threading: ownership, lock order, callbacks on the GPU thread, lifetimes, and
  exceptions across `-fno-exceptions` boundaries.
- Frontends: Qt, `eden-cli`, Android/JNI, and shared configuration.

Read the pinned dependency source or local patch when a claim depends on it.
Be honest about likelihood and cost, with a real `file:line`.

## 4. Prove it

State where the safety fact sits on the evidence ladder:

1. The change author said so.
2. A real `file:line` or dependency source shows it.
3. The bad path was walked and cannot happen.
4. A script or test runs the real code and fails loudly if wrong.
5. A repro in the running app shows it.

Aim for step 4 as the default and step 5 when behavior is platform or GPU
specific. Keep proof commands in the report. For an emulator run, use the
bounded lab workflow (`tools/nx2/lab_ctl.py`, stop with `lab_ctl stop`) and do
not touch an emulator the user launched.

## Output

- **What it does:** what changed, including the non-obvious part.
- **Safety fact:** state it, the ladder step reached, and the proof output. Write
  `unproven` if no proof was obtained.
- **Risks:** each names how it breaks, `file:line`, likelihood, cost, and how to
  check. Paste proof for material risks.
- **Cleared:** what was checked and why it is fine.
- **Before merge:** the cheapest test or repro that catches the real bug.

For a wide change, run independent reviewers with the `interrogate` skill and
merge only verified findings. Keep the output concise and apply `unslop`.
