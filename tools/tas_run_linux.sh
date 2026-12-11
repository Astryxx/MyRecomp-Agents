#!/bin/sh
# Runs a TAS script (docs/tas.md) on the Linux build without a display (tools/run_test_linux.sh)
# and with an empty save folder. The results are in out/linux/tas/: <tag>.log, <tag>.csv and
# shots/<tag>/.
#   sh tools/tas_run_linux.sh tools/tas/selftest.tas [seconds] [tag]
# Prints "<tag> : OK" and exits with code 0 if all checks passed. Other exit codes: 1 a check
# failed or the game stopped before the end of the script, 2 the run exceeded its time limit,
# 3 an "until" command exceeded its time limit.
script=$(realpath "$1") || exit 1
secs=${2:-1200}
tag=${3:-$(basename "$1" .tas)}
root=$(realpath "$(dirname "$0")/..")
out=$root/out/linux
mkdir -p "$out/tas"
nand=$(mktemp -d)
rm -rf "$out/shots"
rm -f "$out/MyRecompAgents.log"   # a run that never starts must not report an old log
sh "$root/tools/run_test_linux.sh" "$secs" --nobox --skip-launcher --mute --scale 2 \
    --data "$root/game/R6QE69" --nand "$nand" --tas "$script" --telemetry "$out/tas/$tag.csv" > /dev/null
run=$?
rm -rf "$nand"
cp "$out/MyRecompAgents.log" "$out/tas/$tag.log" 2>/dev/null || : > "$out/tas/$tag.log"
if [ -d "$out/shots" ]; then
    rm -rf "$out/tas/shots/$tag"
    mkdir -p "$out/tas/shots"
    mv "$out/shots" "$out/tas/shots/$tag"
fi
log=$out/tas/$tag.log
code=$(sed -n 's/.*TAS: .* quit (\([0-9]*\)).*/\1/p' "$log" | tail -1)
fails=$(grep -E "TAS: FAIL|^\[E |FATAL" "$log")
# the game's exit code decides first: a crash or a FATAL error writes no "quit" line
if [ "$run" = 124 ] || [ "$run" = 137 ]; then result="TIMEOUT after $secs s"; status=2
elif [ -z "$code" ]; then result="FAILED (the game exited with code $run before the end of the script)"; status=1
elif [ "$code" = 0 ] && [ "$run" = 0 ] && [ -z "$fails" ]; then result=OK; status=0
else result="FAILED (exit $run)"; status=$code; [ "$status" = 0 ] && status=1
fi
echo "$tag : $result"
grep -o "TAS: [0-9]* passed.*" "$log" | tail -1 | sed 's/^TAS: /  /'
[ -n "$fails" ] && echo "$fails" | head -5 | sed 's/^/  /'
exit $status
