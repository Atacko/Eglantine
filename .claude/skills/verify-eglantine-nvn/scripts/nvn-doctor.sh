#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -u

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
cd "$root" || exit 1

run_dir=${EGLANTINE_NVN_RUN_DIR:-/tmp/eglantine-nvn-run}
if [[ "${1:-}" == "--run-dir" ]]; then
    if [[ $# -lt 2 ]]; then
        printf 'usage: %s [--run-dir DIR]\n' "$0" >&2
        exit 2
    fi
    run_dir=$2
fi

fail=0

printf 'repo=%s\n' "$root"
printf 'git_head=%s\n' "$(git rev-parse --short=12 HEAD 2>/dev/null || printf unknown)"
printf 'os=%s\n' "$(uname -srm 2>/dev/null || printf unknown)"

if [[ -f build/CMakeCache.txt ]]; then
    for key in BUILD_TESTING YUZU_TESTS CMAKE_BUILD_TYPE CMAKE_CXX_COMPILER; do
        value=$(grep -m1 "^${key}:" build/CMakeCache.txt | cut -d= -f2- || true)
        printf '%s=%s\n' "$key" "${value:-unset}"
    done
else
    printf 'doctor: build/CMakeCache.txt is missing\n' >&2
    fail=1
fi

if [[ -x build/bin/tests ]]; then
    printf 'binary.build/bin/tests=present\n'
    if counts=$(build/bin/tests --list-tests "[nvn]" 2>&1); then
        listed=$(printf '%s\n' "$counts" | sed -n 's/^\([0-9][0-9]*\) matching test cases*$/\1/p' | tail -1)
        printf 'nvn_tests=%s\n' "${listed:-unknown}"
        hidden=$(printf '%s\n' "$counts" | grep -ac '^      .*\[\.' || true)
        if [[ "$hidden" -ne 0 ]]; then
            printf 'doctor: %s hidden tests also carry [nvn], so "[nvn]" runs them; tag them only with their hidden tag\n' "$hidden" >&2
            fail=1
        fi
    else
        printf 'doctor: build/bin/tests could not list [nvn] tests\n' >&2
        printf '%s\n' "$counts" >&2
        fail=1
    fi
else
    printf 'binary.build/bin/tests=missing\n' >&2
    fail=1
fi

if command -v vulkaninfo >/dev/null 2>&1; then
    printf 'vulkaninfo=present\n'
    if summary=$(vulkaninfo --summary 2>&1); then
        printf '%s\n' "$summary" | grep -E 'GPU[0-9]|deviceName|deviceType|driverName|driverInfo|apiVersion' | head -60 || true
        printf 'vulkan_devices=%s\n' "$(printf '%s\n' "$summary" | grep -cE '^GPU[0-9]+:' || true)"
        printf 'tests_device=EDEN_TEST_VK_DEVICE (default GPU0); all NVN GPU tests use vulkan_fixture\n'
    else
        printf 'vulkaninfo=unavailable_or_failed\n'
        printf '%s\n' "$summary" | head -20 >&2 || true
    fi
else
    printf 'vulkaninfo=missing\n'
fi

printf 'nvn_run_dir=%s\n' "$run_dir"
printf 'evidence_dir=%s/evidence\n' "$run_dir"

exit "$fail"
