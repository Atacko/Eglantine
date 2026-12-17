---
name: delete-comment
description: "Audit and delete code comments in Eglantine under ADR 0001: classify each comment as tautology, excuse, stale, or decision record; delete tautology/stale comments, move decision records to docs/adr, file issues for excuse-driven hacks, and tighten the ratchet baseline."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Delete comments

Full policy: `docs/adr/0001-code-comments-are-banned.mdx` and
`docs/adr/README.mdx`. Linter: `tools/comment-lint.py`. Baseline:
`tools/comment-lint-baseline.json`.

## Rules

- Never delete SPDX/license headers or tool directives (`clang-format`,
  `NOLINT`, `shellcheck`, `noqa`, and similar).
- Classify every comment you touch:
  - **Tautology**: repeats what the code says. Delete it.
  - **Stale**: refers to removed code or obsolete behaviour. Delete it.
  - **Excuse**: lets a shortcut stand. Delete it and file an issue for the
    shortcut. Search open issues first so you do not spam duplicates.
  - **Decision Record**: records an important non-obvious decision. Add an ADR
    under `docs/adr/` with the next number, add it to `docs/adr/README.mdx`,
    then delete the comment.
- The ratchet only goes down. Never raise a baseline count. New files must have
  zero comments. Use `--update` after deleting comments, then `--check`.
- File issues with `gh issue create --repo Eglantine-Community/Eglantine`,
  include the context and an AI disclosure sentence per
  `docs/policies/AI.mdx`.
- Enable the tracked hook once per clone:
  `git config core.hooksPath hooks`. CI runs the same check even if the local
  hook is not enabled.
- Do not rewrite code in the same change as a comment sweep unless needed to
  delete an excuse comment. Keep batches reviewable.

## Workflow

1. Measure the remaining debt:

   ```sh
   python3 -I tools/comment-lint.py --stats
   python3 -I tools/comment-lint.py --list | head -40
   ```

2. Pick one subsystem or a small batch of files. Read every comment in the
   selected files, including block comments and trailing comments.

3. Apply the action for each comment:
   - delete tautology/stale comments;
   - move decision records into `docs/adr/` and link them from the index;
   - delete excuse comments and open a focused issue for each hack.

4. Tighten the ratchet and check the result:

   ```sh
   python3 -I tools/comment-lint.py --update
   python3 -I tools/comment-lint.py --check
   python3 -I tools/comment-lint.py --check --baseline-ref origin/nx2
   git diff --check
   ```

5. Validate the touched files. Comment-only changes still need a build or the
   narrowest relevant test if header layout changed.

6. Report the files cleaned, lines removed, issues filed, ADRs added, and the
   remaining comment total from `--stats`.

## Estimate

```sh
python3 -I tools/comment-lint.py --stats
```

`comment-only lines` is the number of source lines that disappear when all
non-exempt comments are deleted. `trailing comment lines` only shrink lines.
