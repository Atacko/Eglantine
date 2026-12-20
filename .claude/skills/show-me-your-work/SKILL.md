---
name: show-me-your-work
description: "Keep a reviewable TSV decision trail for long Eglantine runs: one row per decision with timestamp, phase, decision, why, evidence pointer, and result. Local by default; commit only when the reviewer needs it."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Show me your work

Use for long, unattended, multi-phase, or high-risk work where a reviewer needs
to reconstruct what happened and why.

## Format

Use one append-only TSV file with a header row:

```text
ts	phase	decision	why	evidence	result
```

- `ts`: ISO8601 timestamp.
- `phase`: the workstream or phase.
- `decision`: what was chosen or done, one line.
- `why`: why, in plain words; name a principle if it drove the choice.
- `evidence`: a pointer, never a paragraph: commit SHA, PR/issue number,
  `file:line`, command output path, test log, capture, or artifact path.
- `result`: observed outcome or predicate state, such as `tests green`,
  `reverted`, `pixel diff 0`, `INCONCLUSIVE`, or `open`.

Keep cells single-line. Apply `unslop` to row text. For a new conversation
continuing an existing log, start with a `start` phase row whose evidence names
this run.

## When to log

Log decisions and checkpoints: a fork chosen, a unit completed with its
verification result, a pivot or revert with its trigger, a blocker, or a gate
fix. Skip routine commands and self-evident actions. Record evidence produced by
a committed or repeatable script, not a one-off claim.

## Location and audit

Keep the trail at `decisions.tsv` in the work directory or
`.audit/<task-slug>.tsv` when several efforts run at once. Leave it out of git
by default; commit it only when the work is ambitious enough that a reviewer
needs the trail to trust the result.

Before handing back, audit the trail against what actually happened: every row
must map to a real decision/action and every evidence pointer must resolve and
show what the row claims. Append corrective rows; never edit or delete history.
If a separate reviewer or subagent is available, have it scan for weak evidence,
skipped verification, risky choices, and gaps, then report those under an
`Attention` heading with the reviewer's model. No flags is valid.

## Report

Name the trail path, the work verified, the open items, and anything the
reviewer should pay attention to. Do not include raw logs inline.
