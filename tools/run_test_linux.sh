#!/bin/sh
# Runs the Linux build headless for at most <seconds> (Xvfb; lavapipe unless VK_ICD_FILENAMES
# is set), from out/linux, with the given game arguments. The time limit applies to the game
# itself, inside xvfb-run, so a run never outlives it (xvfb-run then stops its X server). The exit
# code is the game's, or 137 if the time limit stopped the game.
#   sh tools/run_test_linux.sh 300 --nobox --skip-launcher --mute --scale 1 \
#       --data ../../game/R6QE69 --nand /tmp/myrecomp_nand --script ../../tools/scripts/new_game.txt
secs=$1
shift
cd "$(dirname "$0")/../out/linux" || exit 1
# the development folder is a portable installation, as out/ on Windows: the log stays here
[ -f portable.txt ] || echo "Development folder: portable installation." > portable.txt
unset WAYLAND_DISPLAY
export DISPLAY=
export SDL_AUDIO_DRIVER="${SDL_AUDIO_DRIVER:-dummy}"
export VK_ICD_FILENAMES="${VK_ICD_FILENAMES:-/usr/share/vulkan/icd.d/lvp_icd.json}"
export DXVK_LOG_LEVEL="${DXVK_LOG_LEVEL:-warn}"
xvfb-run -a -s "-screen 0 1280x720x24" timeout -s KILL "$secs" ./MyRecompAgents "$@"
status=$?
case $status in
    124 | 137) echo "stopped after $secs s" ;;
    *) echo "exited with code $status" ;;
esac
exit $status
