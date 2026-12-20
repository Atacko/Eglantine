# AGENTS

Read and follow the AI policy found in `docs/policies/AI.mdx`, and the coding policies found in `docs/policies/Coding.mdx`.

When the user asks, you may create local commits, open pull requests, or file issues on their behalf. Follow the [AI policy](docs/policies/AI.mdx) and use the [default PR template](.github/PULL_REQUEST_TEMPLATE.md) for pull requests. Push commits only when the user explicitly authorizes it.

## Issue ownership

- Before working on a tracked issue, read the description of its GitHub Project for project-specific instructions. Those instructions apply alongside this file.
- When the user authorizes you to work on a GitHub issue, claim it before editing, creating a branch/worktree, or opening a PR: check assignees, Project Status, claim comments, linked PRs and remote branches matching the issue.
- Never start work if the issue already has any assignee, an active claim, or an open linked PR. Report the owner instead of duplicating work.
- To claim an unassigned ready issue: assign the human user as the sole assignee, set Project Status to `In progress`, and post a timestamped comment naming your agent/run, planned branch and scope. Re-read the issue to confirm the claim succeeded; if someone else claimed it, back off.
- Keep one issue to one branch/PR. Open the PR early and link it from the issue. Only tick acceptance/verification boxes with evidence, and disclose AI use per `docs/policies/AI.mdx`.
- If blocked or abandoning work, comment with branch/commit status and remaining work, unassign the owner, and set Status to `Blocked`, `Backlog` or `Ready`. Never leave a stale claim.
- Do not reassign, close, overwrite or comment over another owner's active claim/branch/PR. Do not post duplicate claims, reviews or automated comments.
- Items in a Project that are drafts, `watchlist` leads or `child_of_bundle` rows are not claimable until promoted to a real `Ready` issue.

## Comments and decision records

- Code comments are banned by `docs/adr/0001-code-comments-are-banned.mdx` and the [coding policy](docs/policies/Coding.mdx#comments). Only SPDX/license headers, formatter/linter directives and attributions of code taken from other projects (`Adapted from <url>`, with that project's SPDX lines in the file header) are allowed.
- Put important rationale or tradeoffs in `docs/adr/` and add new records to `docs/adr/README.mdx`. Put shortcuts and missing implementations in issues, not comments.
- Before committing, run `python3 -I tools/comment-lint.py --check`. After deleting comments, run `python3 -I tools/comment-lint.py --update` to tighten `tools/comment-lint-baseline.json`. Never increase a baseline count; new files must contain no comments.
- Enable the tracked pre-commit hook once per clone: `git config core.hooksPath hooks`. CI also runs the check on every pull request and push via `.github/workflows/comment-lint.yml`.
- Use `.claude/skills/delete-comment/SKILL.md` when auditing or deleting existing comments.
- HLE behaviour taken from Switchbrew or libnx is indexed in `docs/developer/switchbrew.mdx`. Look there before searching the web, and add an entry when new code relies on Switchbrew.

## Documentation

Documentation is part of the change, not a follow-up. Whenever a change alters
user-visible or developer-facing behavior, settings, defaults, commands, paths,
environment variables, or workflows, update the matching page under `docs/` in
the same commit. If no page exists, add one and link it from `docs/index.mdx`
and the relevant user or developer index. Verify claims against the current
source and check links in the pages you change. All documentation content
lives under `docs/`. The site rebuild runs through
`.github/workflows/docs-dispatch.yml` when documentation changes reach
`nx2` or `nx2-experimental`.

## Switch 2 (NX2) work

- Build: `ninja -C build -j$(nproc) yuzu eden-cli tests` (`bin/eglantine` is the Qt app, `bin/eden-cli` the SDL one used for unattended runs). Lowering tests: `./build/bin/tests "[ampere]"`.
- Skills under `.claude/skills/`: `nx2-shader-triage` (rejected native shaders, lowering, visual bugs) and `nx2-lab-automation` (booting a game hidden, scripted keys, frame capture with `tools/nx2/lab_ctl.py`).
- Bound every unattended emulator run (`lab_ctl.py launch --max-seconds`, then `lab_ctl.py stop`): a forgotten hidden instance holds the user's GPU.
- Live debug server (`EDEN_NX2_DEBUG_SERVER=127.0.0.1:6545`, adapter `tools/nx2/debug_mcp.py`): status, screenshots, log tail, frame captures, shader rejects, guest memory reads and input on a running game, without a relaunch. See `docs/nx2/debug-mcp.md`. Try a live experiment before asking the user for a new build or run, restore every hash you reject, and never start or stop an emulator the user launched.

## Shader catalogue

`tools/nx2/catalog/<program id>.json` lists, per game, the native programs people have identified (what they draw, how it was found), so the next investigation starts from them. Entries are keyed by native program key (the shader dump and shader lab key, the same in every build); `hash` is the frame dump / `reject_shaders` hash, which changes when that program's lowering changes. `tools/nx2/catalog/README.md` has the format.

- The shader lab (`tools/nx2/shader_lab.py`) saves what you name to your local copy (`EDEN_NX2_CATALOG_DIR`, default `%APPDATA%\eglantine\nx2-catalog` or `~/.local/share/eglantine/nx2-catalog`), which carries over between builds and checkouts. Programs identified another way (debug server rejects, frame dumps): `python3 -I tools/nx2/catalog.py add --title <program id> --key <key> [--hash <hash>] --object "..." --how "..."`.
- **Every commit uploads the catalogue when yours has more.** Before each commit run `python3 -I tools/nx2/catalog.py status`. If it exits 1 (your local copy has entries the repo copy lacks, or newer ones), run `python3 -I tools/nx2/catalog.py merge` and commit the changed `tools/nx2/catalog/*.json` as its own commit (`tools/nx2: catalogue: <game>: <n> programs`) next to your work, so it goes up with the same push. If the repo copy already has everything, change nothing. `merge` only adds and updates; never delete entries from the repo copy.
- Names, stages and short notes only: no shader code, textures, dumps or other game data.

## VTX-HLE

The VTX-HLE graphics path (`src/core/hle/nvn/`, `src/video_core/nvn/`, `src/video_core/renderer_vulkan/nvn/`, `src/common/vtx_hle_settings.*`, the `nvn_*` host shaders and `src/tests/nvn/`) comes from FUKKO by Vortex727. Any commit or release that copies or adapts it keeps `vtx-hle/NOTICE`, the SPDX headers of those files and the credit line "VTX-HLE by Vortex727 (https://github.com/Vortex727/FUKKO)". See `vtx-hle/README.md`.
