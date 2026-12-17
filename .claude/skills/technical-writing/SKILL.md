---
name: technical-writing
description: "Write and review Eglantine developer docs, ADRs, PR descriptions, commit messages, and issue reports so a tired engineer understands them on the first read."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Technical writing

Write for a developer who is new to this area and reads once. Follow the
repository documentation rules in `AGENTS.md` and the AI policy in
`docs/policies/AI.mdx`.

## Pick the mode

- **Tutorial:** learning by doing. Say what the reader will build. Every step
  produces a visible result. Link explanations instead of expanding them.
- **How-to:** steps to a goal. Assume competence. Action only. Name the guide
  after the task.
- **Reference:** lookup facts. Dry, complete, and sure. Mirror the structure of
  the thing described.
- **Explanation / ADR:** why a decision exists. Give context, constraints,
  alternatives, and consequences. Opinion belongs here, not in reference pages.

One document uses one mode. Split and link instead of mixing modes.

## Sentences

- Talk to the reader as "you" in the present tense. Say who does what.
- Write instructions as commands. Put a condition before the step it guards.
- Cut words that do no work. Use the short everyday word and the real symbol,
  file, flag, or command name.
- One instruction per sentence; split other sentences that carry two thoughts.
  Keep instructions under about 20 words and other sentences under about 25.
- Keep words such as "only" and "not" next to the word they change. Make every
  "it", "they", and "this" point at one obvious thing.
- Use periods instead of semicolons, em dashes, and slashes. Avoid "(s)".
- Call each thing by one name everywhere. Do not invent jargon; explain a named
  pattern the first time you use it.
- Avoid idioms, colloquialisms, Latin abbreviations, and metaphors. Use
  serial commas. Drop "etc." and phrases such as "simply" or "quickly" in
  procedures.
- Link with words that say where the link goes. Use sentence-case headings, one
  `#` heading per page, and no skipped heading levels.
- Use numbered lists for sequences and bullets for everything else. Introduce a
  list with a complete sentence and keep items parallel.
- Put code in code font and UI elements in bold. Use real paths and real
  counts. Include the command that regenerates or verifies a count.

## Repository details

- Documentation lives under `docs/`. When behavior, settings, commands, paths,
  environment variables, or workflows change, update the matching page in the
  same commit. Link new pages from `docs/index.mdx` and the user or developer
  index.
- Use `.mdx`. Existing frontmatter and sidebar conventions apply.
- Verify links against the current source. Do not claim a command or option
  exists unless it is in the tree.
- PR descriptions and commit messages are writing too. Lead with the problem
  and change, then verification. Do not paste logs, SHA lists, or metric tables;
  link them. Follow the default PR template and disclose AI use as required.
- Product UI strings are not documentation; follow the frontend's copy style.
- Apply the `unslop` skill after drafting.
