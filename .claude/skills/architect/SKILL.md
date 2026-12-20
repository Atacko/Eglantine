---
name: architect
description: "Sketch two viable designs for a non-trivial Eglantine change before editing code: types, signatures, ownership, lifetimes, module boundaries, and test seams. Pick the shape with one owner per state and the smallest caller surface."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Architect

Use before implementing a non-trivial change, especially when jumping to code
would lock in the wrong shape. Do not edit production code in this pass.

## Trace

1. Read the affected files, callers, tests, build files, and relevant ADRs.
2. Name every system the change touches: C++ modules, shared state, threads,
   the GPU split/device, filesystem/VFS, guest ABI, frontends, and packaging.
3. State the actual constraints from the code: existing types, ownership,
   `-fno-exceptions` targets, lock order, platform paths, and ABI layouts.
4. Find the one state that makes the design tricky and ask who should own it.

## Sketch two shapes

Write two different designs for comparison, not one design with cosmetics:

- types and public signatures;
- state owner and lifetime;
- data flow and thread or callback boundary;
- error/cancellation path;
- test seam and how a unit or executable check proves each behavior;
- migration or deletion of old callers and dead code.

Use the repository guidelines in `docs/policies/Coding.mdx`: avoid unnecessary
virtual dispatch, RTTI, recursive locks, heap indirection for small objects, and
new dependencies. Keep cross-platform builds and exception boundaries in view.

## Pick

Choose the shape where:

- each piece of state has one owner;
- each task has one supported path through the code;
- illegal combinations are rejected by types or constructors where practical;
- callers know the least;
- old code and compatibility shims are deleted in the same change;
- the smallest diff proves the design.

Prefer subtraction and simple data structures. Do not introduce layers without
a second concrete user. If the work is a large or contested design, run
`interrogate` on the two sketches or compare them with independent reviewers.

Record an ADR under `docs/adr/` when the decision is non-obvious enough that a
future maintainer would ask why. Break implementation into small verifiable
units, each with a check.

## Reply

Return the two sketches, the chosen shape and why, affected files, the test or
verification plan, and any open risks. Do not implement until the shape is
accepted or the user asks you to proceed.
