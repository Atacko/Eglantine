#!/usr/bin/env bash
# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later

set -euo pipefail

if [[ $# -ne 1 ]]; then
    printf 'usage: %s RUN_DIR\n' "$0" >&2
    exit 2
fi

run_dir=$1
if [[ ! -d "$run_dir" ]]; then
    printf 'cleanup: run directory not found: %s\n' "$run_dir" >&2
    exit 1
fi

pid_file="$run_dir/eglantine.pid"
if [[ -f "$pid_file" ]]; then
    pid=$(tr -d '[:space:]' < "$pid_file")
    if [[ "$pid" =~ ^[0-9]+$ ]] && kill -0 "$pid" 2>/dev/null; then
        command_name=$(ps -p "$pid" -o comm= 2>/dev/null | tr -d '[:space:]' || true)
        case "$command_name" in
            eglantine*)
                kill -TERM "$pid" 2>/dev/null || true
                for ((attempt = 0; attempt < 50; attempt++)); do
                    if ! kill -0 "$pid" 2>/dev/null; then
                        break
                    fi
                    sleep 0.1
                done
                if kill -0 "$pid" 2>/dev/null; then
                    kill -KILL "$pid" 2>/dev/null || true
                fi
                printf 'stopped pid=%s\n' "$pid"
                ;;
            *)
                printf 'cleanup: refusing to stop pid=%s command=%s\n' "$pid" "$command_name" >&2
                ;;
        esac
    fi
    rm -f "$pid_file"
fi

rm -rf "$run_dir/scratch"

if [[ -d "$run_dir/evidence" ]]; then
    printf 'preserved evidence=%s\n' "$run_dir/evidence"
    find "$run_dir/evidence" -maxdepth 1 -type f -printf '%f\n' | sort
else
    printf 'cleanup: no evidence directory at %s\n' "$run_dir/evidence" >&2
    exit 1
fi
