---
name: why
description: "Answer why an Eglantine behavior, threshold, or design choice exists from commits, PRs, issues, ADRs, and docs. Cites the record and marks inferences; use how for runtime behavior."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Why

Answer from the record, not from a guess about the current code.

## Sources

Check in this order, as relevant:

1. `docs/adr/` and the ADR index; `docs/developer/switchbrew.mdx` for
   Switchbrew/libnx-derived HLE behavior.
2. Git history for the file or symbol: `git log`, `git blame`, reflog only when
   needed, and the introducing commit plus later changes.
3. PR and issue discussions (`gh pr view`, `gh issue view`, `gh search`), commit
   messages, reverts, and follow-up fixes. Do not fetch sources outside the
   repository when the question is about this project's behavior.
4. Tests and docs that state the expected behavior or compatibility constraint.

Use `how` for what the code does at runtime; use `why` for motivation,
tradeoffs, regressions, thresholds, and compatibility choices.

## Method

- Find the change that introduced the behavior and each later change that
  altered it. Cite the commit, PR/issue number, or ADR.
- Quote the substantive reason from the record in your own words, preserving
  uncertainty when the author was unsure.
- Separate facts stated by authors from your inference. Mark inference clearly.
- If history or docs do not explain why, say so. Do not invent a rationale from
  naming or surrounding code.
- Note relevant constraints that may invalidate an old reason, such as a
  platform change, removed dependency, or new test.

## Output

Lead with the answer, then the cited record points (commit/PR/issue/file:line),
the tradeoff or constraint, and what remains unknown if the record is
incomplete. Keep it concise; apply `unslop`.
