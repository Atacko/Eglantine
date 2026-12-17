#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
run_dir=${EGLANTINE_UI_RUN_DIR:-}

if [[ "${1:-}" == "--run-dir" ]]; then
    if [[ $# -lt 2 ]]; then
        printf 'usage: %s [--run-dir DIR] [qt-ui-tests args...]\n' "$0" >&2
        exit 2
    fi
    run_dir=$2
    shift 2
fi

if [[ -z "$run_dir" ]]; then
    run_dir=$(mktemp -d "${TMPDIR:-/tmp}/eglantine-ui-XXXXXX")
fi

mkdir -p "$run_dir/evidence" "$run_dir/scratch/tmp"
binary="$root/build/bin/qt-ui-tests"
if [[ ! -x "$binary" ]]; then
    printf 'missing %s; configure with -DYUZU_QT_UI_TESTS=ON and build qt-ui-tests\n' "$binary" >&2
    exit 2
fi

export QT_QPA_PLATFORM=${QT_QPA_PLATFORM:-offscreen}
export EGLANTINE_UI_EVIDENCE_DIR="$run_dir/evidence"
export TMPDIR="$run_dir/scratch/tmp"

log="$run_dir/evidence/test.log"
printf 'command=%s' "$binary" | tee "$log"
for argument in "$@"; do
    printf ' %s' "$argument" | tee -a "$log"
done
printf '\n' | tee -a "$log"

set +e
"$binary" "$@" 2>&1 | tee -a "$log"
status=${PIPESTATUS[0]}
set -e

printf '%s\n' "$status" > "$run_dir/evidence/exit-code"
printf 'run_dir=%s\nevidence=%s\nstatus=%s\n' "$run_dir" "$run_dir/evidence" "$status"
exit "$status"
