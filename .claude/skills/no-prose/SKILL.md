---
name: no-prose
description: "Audit Eglantine agent-facing prose in AGENTS.md, docs/policies, docs/adr, and .claude/skills. Replace enforceable rules with types, tests, lints, scripts, or CI, then keep only irreducible operational and judgment rules."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# No prose

Audit unstructured agent-facing instructions and remove rules that code,
tests, lints, or scripts can enforce.

## Inventory and classify

In scope, list `AGENTS.md`, `docs/policies/`, `docs/adr/`, `.claude/skills/`,
and any agent instructions the user names. Classify each individual claim, not
just whole files:

- **Restates code or existing enforcement**: delete it.
- **Mechanically enforceable**: convert to a type, test, lint, script, CMake
  check, pre-commit hook, or CI check, then delete the claim.
- **Judgment call or irreducible operational/policy rule**: keep it, in the
  right on-demand skill or policy rather than an always-on root file.

## Enforce first

1. Look for the existing enforcement surface: `tools/comment-lint.py`,
   `tools/test_comment_lint.py`, `tools/cpp-lint.sh`, `hooks/pre-commit`,
   `.github/workflows/`, CMake options, `src/tests`, and Catch2 tests.
2. When replacing a claim with a check, follow the `correct` skill: make the
   error message name the replacement or the fix, and verify the check fails on
   a real violation before deleting the prose. Never leave duplicate prose
   beside the check.
3. Do not delete operational, security, licensing, AI-disclosure, or crash-risk
   guidance on the strength of an unverified sketch. Keep those rules until
   real enforcing code exists and passes verification.
4. Shrink always-on root files such as `AGENTS.md` to concise rules that checks
   cannot catch. Keep task-specific judgment calls in on-demand skills or
   path-scoped docs. Preserve the policy links in `AGENTS.md`.

## Prefer deletion

Cut instructions that restate package scripts, build commands already in
`docs/Development.mdx`, obvious language rules, or rules a compiler/linter
enforces. Keep real constraints, hardware/protocol quirks, commands that are
not discoverable, and failure modes that require judgment. When in doubt,
measure whether the sentence changes behavior; if not, delete it.

## Optional ablation

For a multi-file audit where the user wants empirical pruning, run the same
representative tasks with the full instructions and with pruned instructions,
grade the resulting diffs or artifacts on observable behavior using fresh
sessions, and drop only prose whose removal does not reduce the observed result.
Do not move over to prose from a single anecdote.

## Report

List files changed, byte or line deltas, deleted restatements, new enforcement
added (with the failing-before evidence), remaining irreducible rules, and any
claims that were left untouched because enforcing code does not exist yet.
