#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
run_dir=${EGLANTINE_NVN_RUN_DIR:-}

if [[ "${1:-}" == "--run-dir" ]]; then
    if [[ $# -lt 2 ]]; then
        printf 'usage: %s [--run-dir DIR] <tag-expression> [Catch2 args...]\n' "$0" >&2
        exit 2
    fi
    run_dir=$2
    shift 2
fi

if [[ $# -lt 1 ]]; then
    printf 'usage: %s [--run-dir DIR] <tag-expression> [Catch2 args...]\n' "$0" >&2
    exit 2
fi

if [[ -z "$run_dir" ]]; then
    run_dir=$(mktemp -d "${TMPDIR:-/tmp}/eglantine-nvn-XXXXXX")
fi

mkdir -p "$run_dir/evidence"
binary="$root/build/bin/tests"
if [[ ! -x "$binary" ]]; then
    printf 'missing %s; configure with -DBUILD_TESTING=ON and build tests\n' "$binary" >&2
    exit 2
fi

evidence="$run_dir/evidence"
log="$evidence/test.log"

{
    printf 'binary=%s\n' "$binary"
    printf 'args='
    printf ' %q' "$@"
    printf '\n'
} > "$evidence/command.txt"

{
    printf 'repo=%s\n' "$root"
    printf 'git_head=%s\n' "$(git rev-parse --short=12 HEAD 2>/dev/null || printf unknown)"
    printf 'git_status_short=%s\n' "$(git status --short 2>/dev/null | wc -l)"
    printf 'os=%s\n' "$(uname -srm 2>/dev/null || printf unknown)"
    printf 'cxx=%s\n' "$(grep -m1 '^CMAKE_CXX_COMPILER:' "$root/build/CMakeCache.txt" | cut -d= -f2- || printf unknown)"
    printf 'build_type=%s\n' "$(grep -m1 '^CMAKE_BUILD_TYPE:' "$root/build/CMakeCache.txt" | cut -d= -f2- || printf unknown)"
    printf 'EDEN_NX2_NVN_HLE=%s\n' "${EDEN_NX2_NVN_HLE:-unset}"
    printf 'EDEN_NX2_NVN_CACHE_DIR=%s\n' "${EDEN_NX2_NVN_CACHE_DIR:-unset}"
    printf 'EDEN_NX2_TRY_BARRIER_MERGE=%s\n' "${EDEN_NX2_TRY_BARRIER_MERGE:-unset}"
    printf 'EDEN_NX2_TRY_DISPATCH_ORDER=%s\n' "${EDEN_NX2_TRY_DISPATCH_ORDER:-unset}"
    printf 'EDEN_NX2_NVN_UBO_SNAPSHOT=%s\n' "${EDEN_NX2_NVN_UBO_SNAPSHOT:-unset}"
    if command -v vulkaninfo >/dev/null 2>&1; then
        vulkaninfo --summary 2>&1 | grep -E 'GPU[0-9]|deviceName|driverName|driverInfo|apiVersion' | head -40 || true
    fi
} > "$evidence/environment.txt"

printf 'command=%s' "$binary" | tee "$log"
for argument in "$@"; do
    printf ' %s' "$argument" | tee -a "$log"
done
printf '\n' | tee -a "$log"

set +e
"$binary" "$@" 2>&1 | tee -a "$log"
status=${PIPESTATUS[0]}
set -e

printf '%s\n' "$status" > "$evidence/exit-code"
grep -aE 'SKIPPED|SKIP|^test cases:|^All tests passed|^assertions:' "$log" > "$evidence/skips.txt" || true
printf 'run_dir=%s\nevidence=%s\nstatus=%s\nskips=%s\n' "$run_dir" "$evidence" "$status" "$(grep -ac 'SKIP' "$evidence/skips.txt" || true)"
exit "$status"
