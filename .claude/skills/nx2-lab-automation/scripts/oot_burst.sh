#!/bin/zsh

# SPDX-FileCopyrightText: Copyright 2026 Eglantine Emulator Project
# SPDX-License-Identifier: GPL-3.0-or-later
# Load the save, leave the camera alone, save every presented frame for a while. Usage: oot_burst.sh <tag> <frames> [launch args]
if [ "$#" -lt 2 ]; then
  echo "usage: oot_burst.sh <tag> <frames> [launch args]" >&2
  exit 2
fi
TAG=$1; N=$2; shift 2
SCRIPT_DIR=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
REPO=${REPO:-$(CDPATH='' cd -- "$SCRIPT_DIR/../../../.." && pwd)}
cd "$REPO" || exit 1
D=${D:-${EGLANTINE_LAB_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/eglantine/ootlab}}
B=$D/burst_$TAG
rm -rf $B; mkdir -p $B
L=(python3 -I tools/nx2/lab_ctl.py -d $D)
D=$D zsh "$REPO/.claude/skills/nx2-lab-automation/scripts/to_gameplay.sh" --max-seconds 300 --env EDEN_NX2_FRAME_CAPTURE=$B "$@" > "$D/oot_burst_${TAG}_boot.log" 2>&1
sleep 5
# PRE="<scancode> <ms>;..." turns the camera/walks before the burst (I/J/K/L = 12/13/14/15 camera).
for k in ${(s:;:)PRE}; do echo "$k" > $D/keys.txt; sleep $(( ${k#* } / 1000.0 + 0.8 )); done
[ -n "$PRE" ] && $L capture --settle 2 --out $D/burst_${TAG}_view.png > /dev/null 2>&1
rm -f $B/nx2-frame-*.tga
echo $N > $B/burst
start=$(date +%s)
while [ -f $B/burst ] && [ $(( $(date +%s) - start )) -lt 10 ]; do sleep 0.5; done
first=$(ls $B | head -1)
sleep $(( N / 20 + 5 ))
cp $D/emulator.log "$D/burst_${TAG}.emulator.log"
$L stop 2>&1 | tail -1
echo "frames: $(ls $B/nx2-frame-*.tga 2>/dev/null | wc -l)"
