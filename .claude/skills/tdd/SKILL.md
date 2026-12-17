---
name: tdd
description: "Use when the user asks for TDD, a failing test, or a regression test, or when an Eglantine bug has a cheap local test path. Write the failing Catch2 or executable check first, then the smallest fix."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# TDD bug fix

When a bug has a clear, cheap test path, make the broken behavior executable
before changing production code. The goal is a focused regression test that fails
before the fix and passes after it.

Do not force a test when it would need broad emulator harness setup, expensive
GPU runs, brittle mocks, or unclear reproduction. Prefer no new test over a bad
test; use the closest deterministic executable check instead.

## Workflow

1. **Understand the bug.** Write the intended behavior and the smallest
   observable reproduction. Check the relevant docs and ADRs.
2. **Choose the narrowest check.**
   - Core logic: Catch2 test under `src/tests`, built with
     `ninja -C build tests`.
   - Existing tag: run `./build/bin/tests "[tag]"` directly.
   - CLI or file behavior: a small script under `tools` or `eden-cli` check.
   - Emulator path: a bounded `lab_ctl.py` run with an observable log, pixel,
     or capture assertion. Clean up with `lab_ctl stop`.
3. **Write the failing test first.** Put it next to the existing tests for that
   subsystem and name it after behavior, not the implementation. Assert what
   callers or the user can observe.
4. **Run before fixing.** Confirm the failure is for the intended reason. If it
   passes or fails elsewhere, fix the test/repro first.
5. **Fix the bug.** Make the smallest production change that satisfies the
   intended behavior. Fix the root cause, not a symptom guard, when the root
   cause is in scope. Do not add comments.
6. **Rerun.** Confirm the regression test passes, then run the narrowest nearby
   suite. Build the touched targets if the test did not cover compilation.

## If a failing test is impractical

Use the closest executable check: a targeted script, manual repro command,
debugger output, frame/log assertion, or snapshot comparison. Say why a unit
test was unsuitable. Never weaken existing assertions to match a wrong
implementation.

## Reply

Name the failing-before test/check and its failure output, the passing-after run
and any nearby validation. If failing-before could not be shown, say so and name
the closest check used.
