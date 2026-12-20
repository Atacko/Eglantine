#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -u

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../../.." && pwd)
cd "$root" || exit 1

run_dir=${EGLANTINE_UI_RUN_DIR:-/tmp/eglantine-ui-run}
fail=0

printf 'repo=%s\n' "$root"
printf 'git_head=%s\n' "$(git rev-parse --short=12 HEAD 2>/dev/null || printf unknown)"

if [[ -f build/CMakeCache.txt ]]; then
    for key in ENABLE_QT BUILD_TESTING YUZU_TESTS YUZU_QT_UI_TESTS; do
        value=$(grep -m1 "^${key}:" build/CMakeCache.txt | cut -d= -f2- || true)
        printf '%s=%s\n' "$key" "${value:-unset}"
        if [[ "$key" == YUZU_QT_UI_TESTS && "$value" != "ON" ]]; then
            printf 'doctor: YUZU_QT_UI_TESTS is not ON\n' >&2
            fail=1
        fi
    done
else
    printf 'doctor: build/CMakeCache.txt is missing\n' >&2
    fail=1
fi

if [[ -f build/src/common/scm_rev.cpp ]]; then
    version=$(grep -m1 '^#define BUILD_VERSION ' build/src/common/scm_rev.cpp | cut -d'"' -f2 || true)
    printf 'build_version=%s\n' "${version:-unknown}"
else
    printf 'build_version=missing\n'
fi

for binary in build/bin/qt-ui-tests build/bin/eglantine; do
    if [[ -x "$binary" ]]; then
        printf 'binary.%s=present\n' "$binary"
    else
        printf 'binary.%s=missing\n' "$binary"
        fail=1
    fi
done

if [[ -x build/bin/qt-ui-tests ]]; then
    if functions=$(QT_QPA_PLATFORM=offscreen build/bin/qt-ui-tests -functions 2>&1); then
        if printf '%s\n' "$functions" | grep -q 'restartPromptShowsEmulatorRestartAndAccepts'; then
            printf 'qt_platform=offscreen ready\n'
        else
            printf 'doctor: qt-ui-tests did not list SettingsRestartUiTest functions\n' >&2
            fail=1
        fi
    else
        printf 'doctor: qt-ui-tests failed to start with QT_QPA_PLATFORM=offscreen\n' >&2
        printf '%s\n' "$functions" >&2
        fail=1
    fi
fi

printf 'temp_config.HOME=%s\n' "${HOME:-unset}"
printf 'temp_config.XDG_CONFIG_HOME=%s\n' "${XDG_CONFIG_HOME:-unset}"
printf 'temp_config.XDG_DATA_HOME=%s\n' "${XDG_DATA_HOME:-unset}"
printf 'temp_config.XDG_CACHE_HOME=%s\n' "${XDG_CACHE_HOME:-unset}"
printf 'temp_config.EGLANTINE_UI_EVIDENCE_DIR=%s\n' "${EGLANTINE_UI_EVIDENCE_DIR:-unset}"
printf 'temp_config.run_dir=%s\n' "$run_dir"

if [[ -n "${EGLANTINE_UI_EVIDENCE_DIR:-}" ]]; then
    case "$EGLANTINE_UI_EVIDENCE_DIR" in
        "$HOME/.config/"*|"$HOME/.local/share/eglantine"*)
            printf 'doctor: evidence directory points inside the user config\n' >&2
            fail=1
            ;;
    esac
fi

if [[ -f "$run_dir/eglantine.pid" ]]; then
    pid=$(tr -d '[:space:]' < "$run_dir/eglantine.pid")
    if [[ "$pid" =~ ^[0-9]+$ ]] && kill -0 "$pid" 2>/dev/null; then
        printf 'recorded_process=running pid=%s\n' "$pid"
    else
        printf 'recorded_process=stale pid=%s\n' "$pid"
    fi
else
    printf 'recorded_process=none\n'
fi

exit "$fail"
