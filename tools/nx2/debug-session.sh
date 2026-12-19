#!/usr/bin/env bash

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
set -u

repo=$(cd "$(dirname "$0")/../.." && pwd)
data=${XDG_DATA_HOME:-$HOME/.local/share}/eglantine
root=$data/debug-sessions
session=$root/$(date +%Y%m%d-%H%M%S)
exe=${EGLANTINE_BIN:-$repo/build/bin/eglantine}

[ -x "$exe" ] || { echo "no binary at $exe" >&2; exit 1; }
mkdir -p "$session"

for f in eglantine_log.txt eglantine_log.txt.old.txt; do
    [ -f "$data/log/$f" ] && cp -p "$data/log/$f" "$session/prev-$f"
done

# shellcheck disable=SC2086
python3 -I "$repo/tools/nx2/session_watch.py" --out "$session" --binary "$exe" \
    --symbols "$root/symbols" ${WATCH_ARGS---ipc-prefix nx2:} >"$session/watch.log" 2>&1 &
watcher=$!
echo "session  $session"
echo "watcher  tail -f $session/watch.log"

ulimit -c 0
preload=$root/crashtrace.so
if [ ! -f "$preload" ] || [ "$repo/tools/nx2/crashtrace.c" -nt "$preload" ]; then
    gcc -shared -fPIC -O1 -o "$preload" "$repo/tools/nx2/crashtrace.c" || preload=
fi
LD_PRELOAD=${preload:+$preload${LD_PRELOAD:+:$LD_PRELOAD}} CRASHTRACE_FILE=$session/crashtrace.txt \
    EDEN_NX2_DEBUG_SERVER=${EDEN_NX2_DEBUG_SERVER:-127.0.0.1:6545} \
    "$exe" --mcp "$@" 2> >(tee "$session/stderr.txt" >&2)
status=$?
echo "emulator exited with status $status" | tee "$session/exit.txt"

for _ in $(seq 40); do
    [ -f "$session/POSTMORTEM.md" ] && break
    sleep 1
done
kill "$watcher" 2>/dev/null
wait "$watcher" 2>/dev/null

if [ -f "$session/POSTMORTEM.md" ]; then
    echo "post-mortem  $session/POSTMORTEM.md"
    sed -n '/^## Minidump/,/^## Kernel/p' "$session/POSTMORTEM.md" | head -40
fi
exit "$status"
