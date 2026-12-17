---
name: how
description: "Explain how an Eglantine subsystem or code path works, where a change belongs, and which layer owns it. Use for walkthroughs, architecture onboarding, and placement/ownership questions."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# How

Answer "how does X work?" and placement questions from the current code and
repository docs. Use `why` when the question is about motivation or history.

## Steps

1. State your interpretation of the scope if it is ambiguous; the user can
   redirect. Identify the subsystem under `src/` and any relevant docs under
   `docs/`.
2. Explore the real code paths: entry points, callers, data types, thread
   ownership, locking, error handling, and tests. Read the CMake target that
   builds the code when the question is about dependencies or placement.
3. For placement/ownership questions, apply the layering rules in
   `docs/DesignOverview.mdx` and `docs/policies/Coding.mdx`, and check existing
   analogous code before proposing a new module.
4. Cite real paths and symbols. Separate what the code does from what you infer.
5. Give a mental model a senior engineer can use to start working: inputs,
   state owners, runtime flow, major branches, failure/cancellation paths, and
   tests that exercise them. Mention public frontends (Qt, `eden-cli`, Android)
   when the path reaches them.

A read-only general-purpose subagent can explore in parallel when the area is
large; return a concise explanation rather than raw file dumps.

## Output

- A short answer first.
- The runtime or architecture flow with named files/symbols.
- Constraints and edge cases that matter for a change.
- Where a new piece belongs, or why the current layer owns it.
- Open questions only when the code does not answer them.
