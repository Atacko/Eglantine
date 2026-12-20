#!/bin/zsh

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
# Boot Ocarina of Time hidden and load the newest save. Extra arguments go to `lab_ctl launch`
# (e.g. --tensor, --env NAME=VALUE). Needs $D/qt-copy.ini with keyboard bindings merged in and
# EGLANTINE_OOT_NUP set to the game NUP. Set EGLANTINE_SHADER_DUMP_DIR to collect shader dumps.
SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO=${REPO:-$(CDPATH='' cd -- "$SCRIPT_DIR/../../../.." && pwd)}
D=${D:-${EGLANTINE_LAB_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/eglantine/ootlab}}
GAME=${EGLANTINE_OOT_NUP:-}
if [ -z "$GAME" ]; then
  echo "to_gameplay.sh: set EGLANTINE_OOT_NUP to the game NUP path" >&2
  exit 1
fi
cd "$REPO" || exit 1
L=(python3 -I tools/nx2/lab_ctl.py -d "$D")
# Unattended runs must be silent: the null audio engine, muted (see mute_audio.py).
if [ -f "$D/qt-copy.ini" ]; then
  python3 "$REPO/.claude/skills/nx2-lab-automation/scripts/mute_audio.py" "$D/qt-copy.ini"
fi
$L stop 2>/dev/null
if [ -n "${EGLANTINE_SHADER_DUMP_DIR:-}" ]; then
  $L launch --hidden --max-seconds 420 --config "$D/qt-copy.ini" \
    --dump-dir "$EGLANTINE_SHADER_DUMP_DIR" --game "$GAME" "$@"
else
  $L launch --hidden --max-seconds 420 --config "$D/qt-copy.ini" --game "$GAME" "$@"
fi
sleep 84; $L press a --hold 200   # title (fully up by ~81 s) -> load screen
sleep 9;  $L press a --hold 200   # newest save
sleep 4;  $L press a --hold 200   # confirm
# Loading is black for ~25-35 s; gameplay is the first bright frame (~145 s from launch).
for i in {1..20}; do
  sleep 4
  luma=$($L capture --settle 1 --out "$D/to_gameplay.png" 2>/dev/null | grep -o '"luma": [0-9.]*' | grep -o '[0-9.]*$')
  [[ -n $luma ]] && (( luma > 0.3 )) && break
done
