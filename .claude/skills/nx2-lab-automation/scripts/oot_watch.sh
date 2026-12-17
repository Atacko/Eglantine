#!/bin/zsh

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
# Run the emulator with the in-emulator white-flash watcher for a while. Usage: oot_watch.sh <tag> <seconds> [launch args]
if [ "$#" -lt 2 ]; then
  echo "usage: oot_watch.sh <tag> <seconds> [launch args]" >&2
  exit 2
fi
TAG=${1:-watch}; SECS=${2:-90}; shift 2
SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO=${REPO:-$(CDPATH='' cd -- "$SCRIPT_DIR/../../../.." && pwd)}
cd "$REPO" || exit 1
D=${D:-${EGLANTINE_LAB_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/eglantine/ootlab}}
B=$D/watch_$TAG
rm -rf $B; mkdir -p $B
L=(python3 -I tools/nx2/lab_ctl.py -d $D)
D=$D zsh "$REPO/.claude/skills/nx2-lab-automation/scripts/to_gameplay.sh" --max-seconds 300 \
    --env EDEN_NX2_FRAME_CAPTURE=$B --env EDEN_NX2_FLASH_WATCH=1 "$@" > "$D/oot_watch_${TAG}_boot.log" 2>&1
sleep 3
for k in ${(s:;:)PRE}; do echo "$k" > $D/keys.txt; sleep $(( ${k#* } / 1000.0 + 0.8 )); done
sleep $SECS
cp $D/emulator.log "$D/watch_${TAG}.emulator.log"
$L stop 2>&1 | tail -1
tr -d '\000' < "$D/watch_${TAG}.emulator.log" | grep -a "flash watch" | tail -20
echo "saved: $(ls $B/flash-*.tga 2>/dev/null | wc -l) frames"
