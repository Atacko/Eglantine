---
name: correct
description: "Turn repeated agent mistakes in Eglantine into structural guards. Use after review corrections or recurring failures: fix architecture first, then types, named lints, tests, and docs last; prove every new check fails on a real past mistake."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Correct

Find mistake classes that agents keep repeating in this repository and make the
next repetition impossible.

## Find the classes

Read recent commits, reverts, review comments, `AGENTS.md`,
`docs/policies/Coding.mdx`, `docs/adr/`, and comments that explain workarounds.
Group mistakes into classes. A class counts once it has happened twice.

## Fix at the highest level that works

1. **Architecture.** Give each piece of state one owner and each task one
   supported path. Hide internals so the wrong import fails. Replace hand-synced
   lists with one source of truth. Delete old ways and dead code.
2. **Types.** Make illegal states unrepresentable. Brand semantic primitives,
   parse external data at the boundary, and make exhaustive switches fail when a
   variant is added.
3. **Lint or CI check.** If bad code still compiles, add a check whose error
   names the replacement or the file to use. `tools/comment-lint.py`,
   `hooks/pre-commit`, `.github/workflows/`, and `tools/cpp-lint.sh` are the
   existing patterns. A ratchet check may fail only when a change adds more of
   an existing problem.
4. **Tests.** Add a focused Catch2 test under `src/tests` or a small executable
   script under `tools` that fails on the real mistake. Fix or delete any test
   that still passes when the behavior breaks.
5. **Docs and agent rules last.** Update `AGENTS.md`, `docs/`, ADRs, or skills
   only for judgment calls nothing can enforce. Do not leave duplicate prose
   beside a check.

## Prove and record

- For each new check, run it against a real past mistake and show the failure
  message. Then run it on the current tree and show it passes.
- Run the same check locally the way CI runs it. Keep it fast and deterministic.
- Add the rule to the relevant policy or skill and say what enforces it. When
  the same correction returns, fix it at the highest level above and update the
  rule or remove it once the mistake cannot happen.
- Avoid exceptions; if one is unavoidable, put it on the offending line with a
  reason and, where the project uses one, an approval note.

## Reply

List each mistake class with its evidence, the level you chose, the check or
change that enforces it, and why a higher level was not enough.
