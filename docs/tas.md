# TAS scripts

A TAS script (`--tas <script>`) tests the game without a player. It controls the Wii Remote, waits for
values in the memory of the game and for disc reads, and writes PASS or FAIL for each check.

A script does not change the code or the data of the game. Input uses the normal controller path. While
a script runs, the game ignores the keyboard, the mouse and all real controllers, and rumble is off.

The language comes from BlackKnightRecomp. This project added Wii Remote buttons, the pointer,
conditions with `or`, variables and loops.

## Run a script

```
powershell -ExecutionPolicy Bypass -File tools/tas_run.ps1 -Script tools/tas/selftest.tas -Seconds 120
sh tools/tas_run_linux.sh tools/tas/selftest.tas 120
```

`tools/tas/selftest.tas` tests the language itself. It needs the USA disc.

The two commands start with an empty save folder. They print the name of the script with `OK` and the
number of passed checks, or the errors. The exit code is 0 only if all checks passed. If an `until`
command gets to its time limit, the run stops and saves the screenshot `FAIL.bmp`.

The results are in `out/tas/` (Linux: `out/linux/tas/`): the log, the screenshots, and a `.csv` file with
one row for each frame. `tas_run.ps1` uses a minimized window, no sound, 2x resolution and low priority.
The `-Full` option turns this off.

## Language

Write one command on each line. `#` starts a comment. Commands run in sequence. Times are in seconds of
video fields (60 for each second). If the PC cannot keep the frame rate, the game falls behind a fixed
time. `until` waits for a state of the game, so it gives the same result on a slow PC.

| Command | Function |
|---|---|
| `wait S` | No input for S seconds |
| `hold S INPUT` | Hold INPUT for S seconds |
| `tap INPUT [S]` | Hold INPUT for S seconds (default 0.1), then release it for 0.1 s |
| `mash INPUT S [P]` | Press INPUT for 0.1 s at intervals of P seconds (default 0.2), for S seconds |
| `set INPUT` | Add INPUT to all commands that follow |
| `set` | Clear the input of the last `set` |
| `point U V` | Move the pointer to the screen fraction (U, V) |
| `nopoint` | Move the pointer off the screen |
| `click U V [S]` | `point U V`, wait S seconds (default 0.5), `tap A` |
| `until COND [mash INPUT [P]] [timeout S] [msg TEXT]` | Wait until COND is true (default time limit 60 s). At the time limit, the run stops with exit code 3 |
| `check COND [msg TEXT]` | Write PASS or FAIL. A FAIL sets the exit code to 1 |
| `let NAME TYPE EXPR` | Save a value as `$NAME` |
| `repeat N` ... `end` | Repeat the commands N times |
| `breakif COND` | Leave the innermost loop if COND is true |
| `mark` | Let `file` conditions count only reads after this command |
| `log TEXT` | Write TEXT to the log and to the telemetry |
| `shot NAME` | Save a screenshot as `shots/NAME.bmp` |
| `dump NAME` | Save the memory as `dumps/NAME.mem1` and `dumps/NAME.mem2` |
| `calls NAME` | Save the function call counts since the last `calls` command as `dumps/NAME.calls` |
| `calls -` | Set the function call counts to zero |
| `watch NAME TYPE EXPR` | Add a telemetry column |
| `alias NAME EXPR` | Give a name to an address expression |
| `include FILE` | Include a different script. The path is relative to this script |
| `quit [CODE]` | Exit the game. The default code is 1 if a check failed, or else 0 |

The `calls` commands need the build from `tools\dev_build.bat counts`.

### INPUT

Join the parts with `+`, for example `hold 2 LY=1+Z`.

- Buttons: `A B C Z 1 2 PLUS MINUS HOME UP DOWN LEFT RIGHT`
- Movement stick: `LX=` and `LY=`, -1 to 1
- Right stick, which moves the pointer: `RX=` and `RY=`, -1 to 1
- Triggers: `LT=` and `RT=`, 0 to 1

### COND

Join conditions with `and` and `or`. `and` has priority: `A and B or C` is `(A and B) or C`.

- `file TEXT` is true if the game read a disc file with TEXT in its path since the last `mark`. The log
  shows each file when the game reads it for the first time. Most game data is in a small number of large
  packages, so a memory condition is often more precise.
- `TYPE EXPR OP VALUE` compares a value in the memory of the game.
  - TYPE: `u8 s8 u16 s16 u32 s32 f32`
  - OP: `== != < <= > >=`
  - VALUE: a number, `$NAME`, `$NAME+N` or `$NAME-N`

### EXPR

An expression contains hexadecimal numbers, names, `+` and `-` offsets, and `[expr]` to read a pointer.
Example: `[[name]+0x174]+0xC0`.

A name is an alias or an entry in `tools/game_addrs.txt`. The program uses the address for the current
disc. If an address is not in the memory of the game, the condition is false and the telemetry cell is
empty.

## Other test tools

- `tools/scripts/` contains input scripts that follow fixed routes, for example `new_game.txt` and
  `load_game.txt`. See [Testing](../README.md#testing).
- `tools/rctl.py` controls a game that runs with `--control <port>`. It can also run Lua code in the
  game. `tools/g3_play.py` used it to play the full story.
