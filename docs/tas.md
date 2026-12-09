# TAS scripts (test automation)

Scripted runs (`--tas <script>`) drive the controller and the pointer with input timed by
game time, wait for values in game memory and for disc reads, and log PASS/FAIL checks.
They never change game code or game data: input goes through the normal controller path,
and everything else only reads guest memory or watches which files the game reads. While a
script runs, real controllers, the keyboard and the mouse are ignored and rumble is off.

The language follows BlackKnightRecomp's TAS scripts, adapted to this game: Wii Remote
buttons, a pointer, conditions, `or`, variables and loops.

## Running a script

`tools/tas/selftest.tas` checks the language itself on the first seconds of boot (USA
release):

```
powershell -ExecutionPolicy Bypass -File tools/tas_run.ps1 -Script tools/tas/selftest.tas -Seconds 120
sh tools/tas_run_linux.sh tools/tas/selftest.tas 120
```

Both start from an empty save folder and print the script's name with `OK` and the number of
passed checks, or what failed; the exit code is 0 only when every check passed. A failed
`until` stops the run with a screenshot `FAIL.bmp`. Logs, telemetry (`.csv`, one row per
presented frame) and screenshots go to `out/tas/` (`out/linux/tas/` on Linux). `tas_run.ps1`
runs minimized, muted, at 2x internal resolution and below-normal priority unless `-Full`.

## Script language

One command per line, `#` starts a comment. Commands run in order; input commands take
game time (video fields, 60 per second), so a script reaches the same screens however fast
the machine renders.

| command | effect |
|---|---|
| `wait S` | no input for S seconds |
| `hold S INPUT` | hold INPUT for S seconds |
| `tap INPUT [S]` | hold for S (default 0.1) then release for 0.1 s |
| `mash INPUT S [P]` | press for 0.1 s every P seconds (default 0.2) for S seconds |
| `set INPUT` / `set` | background input added to everything that follows / clear it |
| `point U V` | the pointer at screen fraction (U, V), until changed |
| `nopoint` | the pointer away from the screen (the game hides its interface) |
| `click U V [S]` | `point U V`, wait S (default 0.5), `tap A` |
| `until COND [mash INPUT [P]] [timeout S] [msg TEXT]` | wait until COND holds (default timeout 60 s); a timeout fails the run (exit code 3) |
| `check COND [msg TEXT]` | log PASS or FAIL without waiting; a FAIL makes the exit code 1 |
| `let NAME TYPE EXPR` | remember a value now, for conditions (`$NAME`) |
| `repeat N` ... `end` | loop |
| `breakif COND` | leave the innermost loop |
| `mark` | `file` conditions only count reads after this point (default: the script start) |
| `log TEXT` | log line and telemetry marker |
| `shot NAME` | screenshot to `shots/NAME.bmp` |
| `dump NAME` | MEM1/MEM2 to `dumps/NAME.mem1/.mem2` |
| `calls NAME` / `calls -` | call counts since the last `calls` to `dumps/NAME.calls` / reset (call-counting build only: `tools\dev_build.bat counts`) |
| `watch NAME TYPE EXPR` | telemetry column |
| `alias NAME EXPR` | a name for an address expression |
| `include FILE` | include another script (path relative to this one) |
| `quit [CODE]` | exit the game (default code: 1 if a check failed, else 0) |

INPUT: buttons `A B C Z 1 2 PLUS MINUS HOME UP DOWN LEFT RIGHT` (the Wii controls the game's
commands are mapped to) joined with `+`, and analog values `LX= LY=` (movement stick),
`RX= RY=` (right stick, which moves the pointer) and `LT= RT=`, -1..1 (triggers 0..1), e.g.
`hold 2 LY=1+Z`.

COND: one or more conditions joined with `and` and `or` (`A and B or C` is `(A and B) or C`):
- `file TEXT`: a disc file whose path contains TEXT was read since the last `mark`; the log
  lists each file the first time it is read (`TAS: ... file ...`). The game keeps most of
  its data in a few large packages, so values in memory often say more
- `TYPE EXPR OP VALUE`: a value in guest memory, TYPE `u8 s8 u16 s16 u32 s32 f32`, OP
  `== != < <= > >=`, VALUE a number or `$NAME`, `$NAME+N`, `$NAME-N` (a `let` value)

EXPR: hex numbers (`0x` optional), names, `+`/`-` offsets and `[expr]` to read a pointer,
e.g. `[[name]+0x174]+0xC0`. Names are aliases and `tools/game_addrs.txt` names, in the
running release's column (the discs carry no symbols). An address outside guest RAM makes
the condition false and the telemetry cell empty.

## Other test tools

The input scripts in `tools/scripts/` (`new_game.txt`, `load_game.txt`, `route_load.txt`;
README, Testing) play fixed routes frame by frame, and the debug tools (the `--control`
port and `tools/rctl.py`, which can also run small Lua chunks in the game) drive a running
game; `tools/g3_play.py` played the whole story with them.
