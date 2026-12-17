---
name: engineering-principles
description: "Compact Eglantine engineering principles for C++, emulator subsystems, tooling, and agent workflows: root-cause fixes, proof by running, type and boundary discipline, subtraction, verifiable units, and context discipline."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Engineering principles

Use these as decision filters. Repository policy in `AGENTS.md`,
`docs/policies/Coding.mdx`, and `docs/adr/` overrides generic advice.

## Code and debugging

- **Fix root causes.** Trace a symptom to the first place the system made a
  wrong decision. Reproduce before changing code. A guard is a fix only when the
  state it handles is legitimate. If two fixes share a failed premise, write the
  premise down and test it before another fix (`attack the premise`).
- **Subtract before adding.** Delete dead paths, stale callers, and redundant
  validators first. Prefer the smallest change that solves the problem. Do not
  add abstractions without a second concrete user.
- **Make illegal states unrepresentable.** Brand semantic primitives, parse
  external data at boundaries, use typed errors/statuses where the subsystem
  expects them, and make variant switches fail when a member is added.
- **Boundary discipline.** Validate at CLI/config/network/guest/IPC/API
  boundaries. Trust internal types; keep business logic in pure functions with a
  thin shell.
- **Model the domain.** Replace scattered booleans and phase checks with one
  state model when branches repeat. Do not force an abstraction when the shape
  is local and unlikely to grow.
- **Minimize reader load.** Collapse forwarding-only wrappers, shrink mutable
  scope, derive values instead of syncing them, and name invariants at the
  boundary. No comments: decisions go in ADRs, shortcuts in issues.
- **Separate before serializing.** Give concurrent writers independent state or
  worktrees. Use locks only for a real shared-writer invariant.
- **Make operations idempotent.** Write temporary files then rename, recognize
  stale partial work, and converge from any interrupted run.
- **Migrate callers then delete legacy APIs.** No compatibility shims in an
  internal refactor. Remove old code in the same wave.
- **Cross-platform and exception boundaries.** Respect Linux/Windows/macOS/
  Android builds, MSVC quirks, `-fno-exceptions` targets, and CMake options.
  Do not widen an allocator/dependency footprint without evidence.

## Tests and verification

- **Prove it works.** Run the real artifact: the Catch2 test, the build, the
  executable, or the bounded lab run. A passing proxy or "it compiles" is not
  proof. Suspect the observation method when a check passes too easily.
- **Test behavior, not implementation.** A test should fail when observable
  behavior breaks and survive internal refactors. Pair "never happens" with a
  case where it happens. Do not weaken existing assertions.
- **Explain the number.** Name the limiter, rule out skipped/cached work and
  errors, keep run counts and spread, and compare end-to-end effect. Use
  `benchmark-checklist` for performance claims.
- **Sequence verifiable units.** Small commits/units each end in a checked
  state. Baseline before treatment; failing test before fix.
- **Encode lessons in structure.** When a correction repeats, add a type, lint,
  test, CI check, or script with an error that names the fix; docs last.
- **Guard the context window.** Route bulk output to subagents or scripts and
  keep summaries, evidence pointers, and open issues in the main thread.

## Delivery

- **Never block on reversible work.** Make a sensible choice, verify it, and
  present the result. Ask before destructive, irreversible, or outward-facing
  actions, PRs, or pushes.
- **Experience first.** For user-facing behavior, polish fewer features and
  keep the core loop tight; verify the actual UI/CLI experience.
- **Show the trail** for long unattended work using `show-me-your-work`.
