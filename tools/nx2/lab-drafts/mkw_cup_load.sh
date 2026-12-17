#!/bin/zsh
S=/tmp/claude-1000/-home-kraibse-clones-Eglantine/04a8eba2-8305-4b0f-95cb-81edb1d67030/scratchpad
D=$S/mkwlab
C=~/.cache/eglantine/shader/0400c3f00006e000/mkw_zero_depth_v1
cd /home/kraibse/clones/Eglantine
L=(python3 -I tools/nx2/lab_ctl.py -d "$D")
rm -f $C/vulkan*.mythos.bin
$L launch --hidden --max-seconds 85 --config $D/qt-copy.ini --binary $S/eden-cli-$1 --keys "35:9,35:11,35.4:-9,35.4:-11,40:4,40.3:-4,43:4,43.3:-4,46:4,46.3:-4,49:4,49.3:-4,52:4,52.3:-4,55:4,55.3:-4,58:4,58.3:-4,62:4" --game "/run/media/kraibse/SOINC/emulation/Switch 2/games/mkw.nup" >/dev/null
sleep 76
$L capture --settle 1 --out $D/q$2-$1.png >/dev/null 2>&1
while pgrep -f "eden-cli-$1" >/dev/null; do sleep 1; done
cp $D/emulator.log $S/mkw-q$2-$1.log
echo "$2 $1 mme_fail=$(grep -a -c 'Native MME' $S/mkw-q$2-$1.log) keys=$(grep -a -c 'Key script:' $S/mkw-q$2-$1.log)"
