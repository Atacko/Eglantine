---
name: delete-comment
description: "Audit and delete code comments in Eglantine under ADR 0001: classify each comment as tautology, excuse, stale, or decision record; use a fresh-pass reviewer; delete tautology/stale comments, move decision records to docs/adr, file issues for excuse-driven hacks, fix trivial flagged code smells, and tighten the ratchet baseline."
version: 1.1.0
author: Eglantine contributors
license: MIT
---

# Delete comments

Full policy: `docs/adr/0001-code-comments-are-banned.mdx` and
`docs/adr/README.mdx`. Linter: `tools/comment-lint.py`. Baseline:
`tools/comment-lint-baseline.json`. Fresh-pass reviewer prompt:
`references/comment-reviewer.md`.

## Scope

Use the files or diff the user named. Otherwise use the current working-tree
diff against the base branch (default `nx2`, or `nx2-experimental` when that is
the current base), including untracked new files. Do not widen the scope on your
own.

## Rules

- Never delete attributions of code taken from another project. Keep or
  rewrite them as `Adapted from <url>` next to the code, and make sure the file
  has that project's SPDX copyright/license lines and `LICENSES/` has the text.
- Never delete SPDX/license headers or tool directives (`clang-format`,
  `NOLINT`, `shellcheck`, `noqa`, and similar). Leave first-line shebangs,
  generated-file banners and text inside string literals (raw strings, CMake
  strings that generate files) alone, and do not edit files listed in
  `EXCLUDED` in `tools/comment-lint.py` (vendored, such as the Gradle wrapper). Inspect lint suppressions: if a
  suppression hides a correctness or safety problem, remove it and flag the
  guilty symbol; a style-only suppression with a valid rule stays.
- Run a fresh-pass read-only review before editing:
  - Spawn a general-purpose subagent with `references/comment-reviewer.md` and
    the scope. Use the harness's general subagent (Claude Code: `Agent` with a
    general-purpose type; OpenCode: `subagent` general; Codex: `spawn_agent`).
  - If no subagent tool exists, run the reviewer prompt yourself in a fresh
    pass over the scope before editing.
  - The reviewer must report only: categories, proposed actions, `MUST KILL`
    symbols, `REVIEW` external-rule keeps, ADR candidates, and skips.
- Audit the report before applying it. Reject application-code edits, scope
  escapes, deletions of protected headers/directives, misstated `MUST KILL`
  reasons, and findings that treat intentional working code as guilty.
- Classify every comment you touch:
  - **Tautology**: repeats what the code says. Delete.
  - **Stale**: refers to removed code or obsolete behaviour. Delete.
  - **Excuse**: lets a shortcut stand. Delete, fix a trivial root cause in
    scope, and file an issue for the remaining hack. Search open issues first
    so you do not spam duplicates.
  - **Decision Record**: records an important non-obvious decision. Add an ADR
    under `docs/adr/` with the next number, add it to `docs/adr/README.mdx`,
    then delete the comment.
- Claims about external rules (dependencies, platforms, vendors, protocols) are
  not automatically keeps. Check the dependency source/docs or platform docs.
  Verified constraints go into ADRs; unverifiable claims stay as a `REVIEW`
  comment and are reported open. Do not delete a claim you could not check and
  could not prove false.
- Treat `IMPORTANT`, `do not remove`, `too risky`, `fine for now`, and long
  justifications as suspects, not exceptions.
- A comment that hides a code smell is a `MUST KILL` finding on that symbol:
  rename, extract, type, remove the dead path, or use the real API. Fix trivial
  findings directly in scope (delete a dead path, drop a parameter, use the real
  API). For a larger reshape, make the smallest in-scope fix, remove every named
  workaround, and report the rest open. Never bolt on symptom guards.
- When a comment states a constraint that can be enforced, prefer encoding it as
  the cheapest type, runtime check, test, or CI lint, then delete the comment.
  If code changes are not pre-approved, report the encoding offer and wait for
  approval. Otherwise delete it, report the constraint open, and sketch the
  out-of-scope work.
- The ratchet only goes down. Never raise a baseline count. New files must have
  zero comments. Use `--update` after deleting comments, then `--check`.
- File issues with `gh issue create --repo Eglantine-Community/Eglantine`,
  include the context and an AI disclosure sentence per
  `docs/policies/AI.mdx`.
- Enable the tracked hook once per clone:
  `git config core.hooksPath hooks`. CI runs the same check even if the local
  hook is not enabled.
- Do not rewrite code in the same change as a comment sweep unless needed to
  delete an excuse comment or fix a trivial flagged smell. Keep batches
  reviewable.

## Workflow

1. Scope the batch and measure the debt:

   ```sh
   python3 -I tools/comment-lint.py --stats
   python3 -I tools/comment-lint.py --list | head -40
   git diff --stat <base>...HEAD
   ```

2. Run the fresh-pass reviewer over the scope using
   `references/comment-reviewer.md`. Use its report as input, not as an
   automatic patch.

3. Audit the report and accept findings. Refuse code edits, scope escapes,
   misstated `MUST KILL`s, or exception-protected deletions. For any `REVIEW`
   item, check the claimed external rule in the dependency/platform source or
   docs; keep it open if you cannot verify it.

4. Apply the accepted actions:
   - delete tautology, stale, and excuse comments;
   - fix trivial flagged smells and remove workarounds in scope;
   - move verified decision records into `docs/adr/` and link the ADR index;
   - move Switchbrew/libnx links and the behaviour they back into
     `docs/developer/switchbrew.mdx`, keyed by symbol, not line number;
   - encode enforceable constraints as types/tests/lints where approved;
   - open or update a focused issue for each remaining hack or unenforced
     constraint.

5. Tighten the ratchet and check the result:

   ```sh
   python3 -I tools/comment-lint.py --update
   python3 -I tools/comment-lint.py --check
   python3 -I tools/comment-lint.py --check --baseline-ref origin/nx2
   git diff --check
   ```

6. Validate the touched files. Comment-only changes still need a build or the
   narrowest relevant test if header layout or code changed.

7. Report: deletion count, files touched, restored comments, `REVIEW` keeps
   with their claimed rules, rejected/rerun review findings, `MUST KILL` fixes,
   ADRs added, encoding offers/encodings, issues filed, open work, and the
   remaining comment total from `--stats`.

## Estimate

```sh
python3 -I tools/comment-lint.py --stats
```

`comment-only lines` is the number of source lines that disappear when all
non-exempt comments are deleted. `trailing comment lines` only shrink lines.
