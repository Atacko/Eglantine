---
name: reflect
description: "Mine the current session for durable Eglantine learnings and route each one to a concrete edit in an existing skill, policy, ADR, or test. Present accepted/rejected proposals before editing."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Reflect

Mine this conversation for durable learnings and route each one to a concrete
change in an existing repository skill or policy. Use only the active session
and repository files; never read unrelated sessions or other projects.

## Find durable learnings

Look for:

- corrections the user gave that would change what a future agent does;
- repo quirks and commands the agent had to discover;
- context the agent could have fetched from `AGENTS.md`, `docs/`, or a skill;
- checks that were skipped or never run on the real artifact;
- skills that should have triggered but did not;
- recurring hacks or shortcuts that need an issue or a structural check.

Keep a finding only if it will still hold in six months, changes future agent
behavior, and maps to a skill, policy, ADR, test, or lint the session actually
used. Drop one-offs and values that drift, such as SHAs, versions, and counts.
Read the target file first and drop anything it already says clearly.

## Route and propose

Prefer structural enforcement over prose: a test, type, named lint, CI check, or
script. For a skill, adjust its `description` if it should have triggered, or
tighten a rule in its `SKILL.md`. For a repository-wide decision, propose an
ADR under `docs/adr/` and update the policy or `AGENTS.md` that points to it.
Keep commit attribution and AI-policy requirements intact.

Before editing any skill or policy, present:

- **Accepted:** problem, exact file/rule, proposed change.
- **Rejected:** finding and why it is not durable or enforceable.
- **Backlog:** useful improvements better done in a separate session.

Wait for approval unless the user already asked you to apply the changes.
Edit only repository files under `.claude/skills/` and the named docs/policy
files. Do not commit or push unless the user asks.
