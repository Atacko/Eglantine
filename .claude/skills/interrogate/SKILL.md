---
name: interrogate
description: "Adversarial review of an Eglantine change or design. Spawn independent reviewers, keep only findings proven by a run, and report them without applying fixes."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Interrogate

Adversaries try to break a change or design. A finding survives only when a
run proves it. Report findings; do not apply fixes.

## Frame

Use the files or diff the user named. Otherwise review the current diff against
the base branch (`nx2` or `nx2-experimental`), including the working tree.

State the intent in a few lines from the user message, commits, PR description,
and linked issues. If intent is unclear, ask before fanning out.

## Fan out

- Spawn 2-4 independent general-purpose subagents if the harness supports them
  (OpenCode: `subagent` general; Claude Code: `Agent` general-purpose; Codex:
  `spawn_agent`). If no subagent tool exists, run the adversary pass yourself.
- Keep reviewers read-only on the shared tree. If a reviewer needs to build or
  run a repro, give it a separate worktree or a clearly named scratch path and
  never let it edit the reviewed files.
- Give each reviewer the scope, intent, and this brief:

> Break this change or design. Prove each finding by running against the real
> Eglantine code: a failing test, a small repro, a lab run, or command output
> that shows wrong behavior. For a design or plan, run a prototype or probe the
> current tree. Keep repros in your own scratch path. Report each finding with
> a title, the exact command, the output it printed, and what the intent
> requires. Omit style, naming, structure, and risks that need a future change
> to matter. No findings is a valid result.

Useful proof surfaces in this repository:

- `./build/bin/tests "[tag]"` or Catch2 tests under `src/tests` for core logic.
- `eden-cli` lab runs through `tools/nx2/lab_ctl.py` for emulator behavior; bound
  every run with `--max-seconds` and stop it with `lab_ctl stop`.
- A focused script that calls the real library or reads the real artifact.
- Compiler or sanitizer checks for type, bounds, and undefined-behavior claims.

## Verify and merge

Rerun every reported command yourself. Keep a finding only when the output shows
the failure and the failure breaks the intent. Drop unproven claims even if they
sound plausible. Merge findings that share one root cause. Do not edit code.

## Output

- **Intent:** the restatement.
- **Findings:** for each verified finding, the exact command, its output, how it
  breaks the intent, and which reviewer found it. Say "no verified findings"
  when none survive.
- **Dropped:** count and reason for unproven findings by reviewer.
- **Open questions:** only facts that could not be checked, with the blocker.
