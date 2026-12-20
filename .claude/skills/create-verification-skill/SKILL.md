---
name: create-verification-skill
description: "Generate a project-local verification skill for Eglantine that drives the real Qt frontend the way a user does, adds Qt UI test support where needed, captures evidence, and cleans up. Use for create-verification-skill or when the project has no scripted UI verification."
version: 1.0.0
author: Eglantine contributors
license: MIT
---

# Create a verification skill

Generate a project-local skill under `.claude/skills/verify-<app>/` that lets
the next agent launch Eglantine, exercise user-facing behavior, capture
evidence, and clean up. Write it for an agent reading cold in the middle of a
task, not for a human tutorial.

## 1. Interview the repository

Answer these from the codebase and only ask the user what cannot be observed:

- **Surface:** identify the primary surface. For Eglantine desktop UI, this is
  the Qt Widgets frontend (`eglantine`/`yuzu` target, `src/yuzu/`,
  `src/yuzu/configuration/`, `src/qt_common/`). Note `eden-cli` and Android as
  secondary surfaces. Do not assume a web or JS stack.
- **Run:** find the real build/launch path from `AGENTS.md`, `docs/Build.mdx`,
  `docs/Development.mdx`, and existing build directory. Use
  `ninja -C build yuzu` for the Qt binary. Check how to isolate config/data
  directories for tests without touching the user's normal config.
- **Drive:** prefer in-process Qt Test (`Qt6::Test`) with real Qt widgets and
  dialogs. Use `QT_QPA_PLATFORM=offscreen` where it works, stable `objectName`
  or accessible names, `QTest::mouseClick`/`keyClick`, `QSignalSpy`, and real
  signal/slot paths. Add widget names only as normal UI metadata, not test-only
  code paths. For full-window external driving, leave Xvfb/AT-SPI/xdotool out
  for now; note it as a future option unless the user asks for it.
- **Observe:** capture evidence from real UI state: widget text/enabled/visible
  state, config files written, restart-prompt choice and result, process exit
  behavior where safe, test command output, and `QWidget::grab()` images.
- **Isolate:** tests and verification runs use temporary config/data paths and
  never write to the user's real config. Never start or stop a game/emulator the
  user launched. If a test needs an emulator process, bound it with
  `--max-seconds` and clean it up.

## 2. Add Qt UI test support if missing

If the repository has no interface to compile/run Qt UI tests, add the smallest
clean CMake option and target that fits the project:

- Gate on Qt being enabled and tests being enabled; do not break normal
  release/CLI-only builds.
- Link only what is needed and keep the target clearly named for UI tests.
- Use `Qt6::Test` and existing Qt/CMake conventions; check whether
  `Qt6TestConfig.cmake` is available before assuming it.
- Provide a documented command to build and run the target and a way to pass a
  single test/case.
- Avoid bringing in a new external dependency when Qt Test can cover the path.

## 3. Generate the verification skill

Write `.claude/skills/verify-eglantine/SKILL.md` with frontmatter (`name:
verify-eglantine`, a concrete `description`, version, author, license) and:

- **Launch:** exact configure/build command and how to launch the isolated Qt
  app/target; readiness signal; teardown.
- **Doctor:** one read-only check for binary existence, version/build, Qt
  platform/plugin readiness, temp config state, and stuck processes from this
  run.
- **Drive:** real harness commands and selectors/APIs for this repository:
  `QTest`, `QSignalSpy`, `objectName`/accessible names, registry/config paths.
  Include how to run a single focused UI test.
- **Evidence:** what a proof contains, where it is stored, and proof standards:
  exercise the real user path and capture action plus resulting state, side
  effects (config files/dialogs), and evidence surviving cleanup.
- **Cleanup:** remove scratch configs/processes created by the run; never kill
  processes by name; preserve evidence.
- **Helpers:** any shipped script is executable and its invocation is shown in
  the skill body.

## 4. Seed the feature map

Create `.claude/skills/verify-eglantine/features/README.md` and one file per
user-facing feature, aiming for 3-5 high-value features first. Each feature file
uses these H2 sections:

- `Sub-features`
- `How to get to it (user POV)`
- `Driving it with <harness>`
- `Gotchas`

Pick concrete Eglantine surfaces such as settings restart prompts, per-game
settings, performance/GPU pages, game list, and controller configuration.
Start at least one feature with the new settings restart-prompt flow and the Qt
UI test seam. Note prerequisites the test data/config must provide; never weaken
a journey to make it pass.

## 5. Prove the generated verification skill

Run its own instructions end to end once: build, launch/drive one mapped
feature, capture evidence, clean up. Confirm evidence still exists after
cleanup. Report the exact commands and output. A generated skill that was never
executed is a draft.

## 6. Respect repository policy

- Code comments are banned; keep only allowed SPDX headers/directives/attribution
  comments. Run `python3 -I tools/comment-lint.py --check`.
- Update relevant docs under `docs/` for new options/commands and link new pages
  from `docs/index.mdx` and the appropriate index. Record architecture decisions
  in `docs/adr/` if needed.
- Follow `AGENTS.md`, `docs/policies/AI.mdx`, and `docs/policies/Coding.mdx`.
- Report changes, generated skill paths, tests/commands run, evidence location,
  cleanup verification, and remaining risks.
