# MyRecomp - Agents

A static recompilation of **MySims Agents** (Wii, EA 2009) to native Windows x64. The game's
PowerPC code is translated to C++ ahead of time and runs on a runtime that stands in for the
Wii hardware and system software.

Supported discs: USA (`R6QE69`), Europe (`R5XP69`) and Japan (`R5XJ13`, *Boku to Sim no Machi Agent*), all revision 0.

**You must own the game.** No game code and no game files are in this repository or in the
release zip: the game is built on your PC from your own disc image.

**Status:** playable from start to finish. The whole story has been played through to the
ending, the credits and post-game free play, with no crashes or errors. All 8 worlds, about 20
interiors, the story's phases, the train map, the Harrier flight, the credits and the four
minigames were compared with Dolphin and match. A real Wii Remote, Xbox controllers and a
phone as a motion controller (DSU) were tested by hand. See [docs/progress.md](docs/progress.md).

## Playing

1. Get the release zip and extract it ("Extract All...") into a folder you own, such as
   Documents or Desktop, not Program Files. Start `MyRecompAgents.exe` from there. Started
   from inside the zip, it says so and stops.
2. Press "Install from disc image..." and pick your own disc image of MySims Agents (USA, Europe
   or Japan; ISO, RVZ, WIA or WBFS). The launcher installs the game data into the data folder
   (below) and checks it; the image is not needed afterwards. It needs about 2.2 GB free.
   "Check all game files" re-checks the install later.
3. It then builds the game for your PC: the recompiler in the exe translates the game's code
   from your disc to C++, and the compiler that comes in the zip (`llvm/`) compiles it into
   `module/<game ID>.dll` (e.g. `module/R6QE69.dll`). About a minute on most PCs, a few minutes on a slow one;
   again only after an update. Nothing else needs to be installed.
4. Press Play.

**The data folder** holds everything the game writes: settings (`config.ini`; F1 in game
changes them too), saves (`nand/`, the Wii's own save format), the installed game data
(`game/`), the game built for your PC (`module/`), shaders compiled on your PC, logs,
screenshots, bug reports, texture packs and dumps. It is `%LOCALAPPDATA%\MyRecompAgents`.
Tick "Portable install" in the launcher before the first install to keep it all in the game's
own folder instead (a `portable.txt` there marks it), for a USB stick or another PC. Installs
from before this choice existed already have their data next to the exe and stay that way.
F1 > System > "Open data folder" shows where it is. The game's own folder then holds only the
program and is written only by updates. The folder names below (`textures/`, `screenshots/`,
`bug_reports/`, `save_backups/`) are inside the data folder.

### Settings (launcher or F1)
| Setting | Default | What it does |
|---|---|---|
| Fullscreen | off | Borderless fullscreen (F11 or Alt+Enter toggle it) |
| VSync | off | Waits for the monitor's refresh, against tearing (the game paces itself) |
| Widescreen (16:9) | on | The game renders 16:9 natively from the Wii's widescreen setting; off gives 4:3 |
| Window size | 1280 x 720 | Window size when not fullscreen |
| Internal resolution | Auto | Auto: at least the window's size, as Dolphin's Auto (3x on a 1080p screen, 4x on 1440p, 6x on 4K). Or 1x (640 x 528) up to 6x; pick 2x on a slow graphics card. Applies at once |
| Lower it when the graphics card falls behind | on | Automatic resolution (under Internal resolution): when the graphics card can't hold the frame rate, the internal resolution drops a step (F1 shows "Lowered for now") and comes back when there is room again. Off keeps the chosen resolution always |
| Anti-aliasing (MSAA) | off | 2x, 4x or 8x: smooths the edges of 3D objects. Applies at once |
| Frame rate | 30 fps | 30 as on a Wii, or 60 (game speed and fade lengths stay the same). Needs a restart |
| PAL mode (50 Hz) | off | European game only: video at 50 Hz, interlaced, as on a PAL TV (the 60 fps option then gives 50). Off is the Wii's PAL60 (EuRGB60) setting: 60 Hz, progressive. Dolphin has the same setting. Needs a restart |
| Anisotropic filtering | off | Sharper textures at grazing angles |
| Edge smoothing (FXAA) | off | Smooths the edges MSAA misses (texture edges, the HUD's scaled art); costs well under 1 ms |
| Sharpening | Off | Contrast-adaptive sharpening of the final picture, 0-100%; helps with Auto resolution below the window's size |
| Console copy filter | off | The Wii's slight vertical blend (the game only uses it on its boot screens) |
| HD texture packs | on | Loads Dolphin-format packs from `textures/<game ID>/` (e.g. `textures/R6QE69/`) if there are any. "Open texture pack folder" opens (and makes) that folder |
| Dump textures | off | F1 > Video, for making packs: saves every texture the game shows as a PNG in `dump/textures/<game ID>/`, named the way packs expect. This run only (`--dump-textures` does the same) |
| Frame-rate counter | off | Frames per second in the top-left or top-right corner, 50-300% size |
| Master volume | 100% | Everything the game plays (music, effects and voice volume are in the game's own Options) |
| Output device | System default | Where the sound plays. System default follows Windows' choice; a chosen device that is unplugged falls back to the default until it's back. Applies at once |
| Swap left and right | off | For speakers or headphones wired the wrong way round |
| Quick start | off | Skips the EA logo and the intro comic: the main menu in about 14 s instead of 70 |
| Skip the launcher | off | Starts straight into the game. The launcher still opens when the game needs installing or rebuilding, or when Shift is held at start (`--launcher` too) |
| Check for updates at start | on | Looks for a newer release on GitHub (Astryxx/MyRecomp-Agents); "Check now", "Download and install", "Open the download page" and "Skip this version" in the launcher and F1 > System > Updates. Nothing is downloaded or installed unless you click it |
| Make a bug report | | F1 > System > Report a problem: one zip in `bug_reports/` with the logs, config.ini and PC details to send with a problem; "Include my saves" adds the newest save |
| Rumble | on | F1 > Input: the gamepad (and a real Wii Remote) vibrates where the Wii Remote would |
| Mouse camera | 100% | F1 > Input: hold the middle mouse button and move the mouse to turn the camera, where the game lets the camera turn (most places have fixed camera angles, as on the Wii). The pointer stays put; a click still centres the camera. Turn speed 25-300%, "Invert up and down" |
| Use a real Wii Remote | on | F1 > Input: a real Wii Remote with its Nunchuk (see [Real controllers](#real-controllers)). Buttons, pointer, shakes, Nunchuk, rumble and the player LED work, and the remote also works the F1 menu and the quit prompt (D-pad, A, B). The keyboard, mouse and gamepads keep working |
| Pair a Wii Remote | | F1 > Input (Windows): pairs a remote with the PC's Bluetooth, as Dolphin does. Press it, then the red SYNC button under the battery cover |
| Sensor bar | above | Where your sensor bar sits (above or below the screen), as in the Wii's own settings |
| Use a DSU motion controller | off | F1 > Input: a controller or phone with a gyro through a DSU server (see [Real controllers](#real-controllers); default 127.0.0.1:26760, slot 1). Turn it to point, shake it to shake the Wii Remote; its buttons and sticks work too. The touchpad button recentres the pointer. Pointer speed 25-300% |
| Invert the sticks' up and down | off | DSU only: for apps that send the sticks upside down, such as DSUController on iPhone |
| Compile shaders in the background | on | Avoids hitches when new effects appear; an object may then show up a frame late |
| Graphics on a second CPU core | on | Like Dolphin's dual core mode. Leave on unless debugging |
| Graphics card | High performance | On a PC with two (most gaming laptops): High performance uses the dedicated card, Power saving the one built into the processor. Needs a restart |
| Language | English | The game's language (the Wii's system language), and that of the launcher and this menu, which switch at once. The Japanese release is always in Japanese (there the setting changes only the launcher and menu); the European one also asks at every start. The game's text changes after a restart |
| Pause when the window is in the background | off | Freezes the game while another window has focus |
| Save the last 20 seconds of sound | | F1 > Audio, or Ctrl+Shift+A: for reporting a sound glitch (`audio_captures/`) |
| Menu size | 100% | Size of the F1 menu and the overlays (100% follows the window) |
| "Press F1" hint | on | A small notice for the first seconds of play |
| Save data | | Import saves from Dolphin (or a folder) and export to Dolphin; backups in `save_backups/` |
| Controls | see below | Every key and button can be rebound |

## Where it comes from

This is a fork of CastawayRecomp (The Sims 2: Castaway), whose recompiler and most of whose runtime come from
[BlackKnightRecomp](https://github.com/yunophilia/BlackKnightRecomp). Castaway is a good base:
it is also an EA Wii game built with CodeWarrior, using the AX audio library and Apt menus, and
its runtime runs the game's own OS, AX, GX library and KPAD recompiled. What changed for
MySims Agents:

* **No ELF on the disc.** Castaway's disc ships its linker ELF; this one ships no symbols. The
  function starts come from [decomp-toolkit](https://github.com/encounter/decomp-toolkit)'s
  analysis (`symbols.txt`), the names from the project's own reading of the game. The analyzer
  seeded with dtk's starts keeps all of them (23,476 functions, 219 jump tables). Every
  runtime address in `tools/game_addrs.txt` is a hex address.
* **Guest setjmp/longjmp.** Every Lua error longjmps out of the script (`luaD_throw`). The
  recompiler turns `blr` into a C++ return, so `tools/recomp.py` places a host `setjmp` after
  each `bl GuestSetjmp`, and the `GuestLongjmp` override restores the guest registers and
  host-longjmps there (`runtime/kernel/guest_setjmp.cpp`).
* **Wii Remote motion input.** The game reads only a Wii Remote and Nunchuk through KPAD: the
  pointer is computed from the IR camera's view of the sensor bar. `runtime/input/motion.cpp`
  (adapted from BlackKnightRecomp) sends the pointer as two sensor bar dots, the Nunchuk
  stick, and shakes as accelerometer pulses. Castaway's GameCube controller and game-specific
  hooks are gone.
* **Real controllers.** `runtime/input/wiimote_real.cpp` talks a real Wii Remote's own HID
  protocol (as Dolphin's real Wii Remote support does), `runtime/input/wiimote_pair.cpp`
  pairs one over Windows' Bluetooth APIs, and `runtime/input/dsu.cpp` is a DSU (cemuhook)
  client for gyro controllers and phones.
* **Release tables** for R6QE69, R5XP69 and R5XJ13: `tools/regions.py`, `runtime/install/releases.cpp`,
  `runtime/install/files_*.inc` (installed files' sizes and SHA-1s only), one address column
  per release in `tools/game_addrs.txt`. Each release keeps its own save folder (its title ID).
  The European game asks for its language at every start; the Japanese one follows the
  language setting (Japanese or another).

## How it works

```
development:        main.dol + dtk symbols.txt ─► tools/analyze.py ─► runtime/module/functions_r6qe69.inc
                                                  (function analysis)  (addresses only, in the repository)

on the player's PC: main.dol (their disc) ─► recompiler in the exe ─► C++ ─► bundled clang, lld-link ─► module/R6QE69.dll
                                              (runtime/module/)                                         (loaded by the exe)
```

* **Recompiler** (`runtime/module/recompiler.cpp`, and its Python original `tools/recomp.py`):
  decodes every Gekko/Broadway instruction (including paired singles and quantized
  loads/stores) and emits one C++ function per guest function. `tools/check_recompiler.py`
  checks that both write the same code.
* **Game module** (`runtime/module/`): the generated code is compiled freestanding (no C
  library) into a DLL that imports nothing; the exe hands it a table of runtime services
  (`runtime/cpu/ppc_module_abi.h`). Guest memory access, interrupt checks and calls between
  game functions stay inline in the DLL, so it runs as fast as code linked into the exe.
* **Runtime** (`runtime/`): the game's own Revolution OS runs recompiled; threads are host
  fibers. Memory-mapped hardware (VI, PI, CP/PE, DSP/AI, EXI, SI, IPC) and IOS (`/dev/di`
  served from the installed disc files, `/dev/fs` with saves in `nand/`) are emulated at a high
  level. GX is rendered with Direct3D 11 on its own thread, audio goes through an AX HLE to
  SDL3.

## Controls

A virtual Wii Remote with a Nunchuk is always connected.

The defaults follow the game's own button map (read from its data):

| Game (Wii) | What it does in MySims Agents | Gamepad | Keyboard / mouse |
|---|---|---|---|
| Nunchuk stick | walk; the Create-a-Sim camera | left stick | W A S D |
| Pointer | everything clickable | right stick | mouse, or I J K L |
| A | interact, select | A (south) | left mouse button, Space |
| B | run (hold), cancel | B (east) | right mouse button, Left Shift, Backspace |
| Z | jump | LB | Z |
| C | centre the camera | RB | C, middle mouse button (a click) |
| D-pad | gadget wheel; turn the camera; menus | D-pad | arrow keys |
| − | pause (save, options, quit) | Back | Esc, Tab |
| + | casebook; skip a cutscene | Start | Enter |
| 1 | map | X (west) | 1, M |
| 2 | tasks | Y (north) | 2, T |
| HOME | asks "Quit the game?" (the Wii HOME Menu is not reachable) | Guide, or Back + Start | H |
| Console Reset button | resets the game | none (bindable) | F2 |
| Screenshot (not a Wii button) | saves the game picture as a PNG in `screenshots/`, at the internal resolution, without the F1 menu | none (bindable) | F12 |
| Turn camera (not a Wii button) | held: the mouse turns the camera (F1 > Input > Mouse camera) | none | middle mouse button |
| Shake the Wii Remote | swing, shake trees, forensics | RT | E |
| Shake the Nunchuk | (not used by this game) | LT | Q |

F1 opens the settings, where every key can be rebound (or edit `config.ini`).

The settings' Enhancements tab changes the game itself; everything there is off by default.
"Unlock all minigames at the arcade" makes the arcade machine offer every puzzle, not only
the ones you have unlocked. "Unlock everything" is the game's own developer switch: every
arcade puzzle and every build-mode item. Both take effect at once.

When Create-a-Sim asks for your Sim's name, just type it: letters (accented ones too) go
into the game's keyboard, Backspace deletes, Enter accepts and Esc cancels. Meanwhile the
keyboard's keys do nothing else; the mouse and controllers still work on the on-screen keys.
With the game's language set to Japanese the game shows a kana keyboard, which needs the
pointer as on the Wii.

The mouse takes over the pointer as soon as it moves; after 8 seconds without use the pointer
leaves the screen, like pointing the Wii Remote away. The pointer is sent to the game as sensor
bar dots, calibrated for this game's KPAD (`tools/scripts/pointer_cal.txt` checks it).
Clicking both sticks together opens the settings.

Gamepads can be plugged in and out while playing; the one used last controls the game and
gets the rumble (with the game window in front).

### Real controllers

**A real Wii Remote** (Windows). Windows' own "Add a device" asks a Wii Remote for a PIN that
can't be typed, so pair it from the game instead: F1 > Input > Wii Remote > **Pair a Wii
Remote**, then press the red SYNC button under the battery cover. Once paired this way, any
button reconnects it later. A sensor bar is needed for pointing: a Wii's own (with the Wii
on) or a powered USB one; set "Sensor bar" to where it sits. A Mayflash DolphinBar in mode 4
works too, and needs no pairing. While the remote sees the sensor bar, it does the pointing;
otherwise the mouse or right stick still do.

**A motion controller over DSU** (the cemuhook protocol, as in Dolphin): a DualShock 4 or
DualSense through DS4Windows, Switch controllers through BetterJoy, a Steam Deck through
SteamDeckGyroDSU, or a phone. On a phone, install a DSU server app (DSUController on iPhone
and Android; AndroidDSU on Android), put the phone on the same Wi-Fi as the PC, and allow
local network access if iOS asks. Then tick F1 > Input > Motion controller (DSU) > **Use a
DSU motion controller** and enter the address and port the app shows (for example
`192.168.1.23:26760`). Turn the controller to point and shake it to shake the Wii Remote. With
DSUController, also tick "Invert the sticks' up and down".

## Building

Requirements (to build, not to play): Windows 10+, Visual Studio 2022 or newer with the C++
workload and the "C++ Clang Compiler for Windows" component, CMake 3.21+ and Ninja, Python 3.10+
for the tools. The first configure
downloads [nod](https://github.com/encounter/nod) (disc images),
[Dear ImGui](https://github.com/ocornut/imgui) and [SDL3](https://github.com/libsdl-org/SDL),
each pinned by hash.

`tools/dev_build.bat` sets up the Visual Studio environment and builds with the
`windows-clang` preset (clang-cl, lld-link, Ninja).

1. Build: `tools\dev_build.bat`. The game is `out\MyRecompAgents.exe`; the build copies clang
   and lld-link of the LLVM that built it into `out\llvm\bin`, as in the release zip.
2. Start it and install the game data from your disc image, or use
   `out\bkr_install <image.iso|.rvz|.wbfs> game\R6QE69` (the scripts and tools look for the
   installed game in `game\<game ID>`). On the first start the exe builds
   `out\module\R6QE69.dll`; `MyRecompAgents.exe --build-module --data <dir>` only builds it.
   The exe is a windowed program: started from a terminal it prints its log there, but the
   terminal doesn't wait for it (in PowerShell, add `| Out-Host` to wait). The log is also in
   `MyRecompAgents.log` next to the exe.
3. Changing the recompiler: change `tools/recomp.py` and `runtime/module/recompiler.cpp` alike,
   then run `python tools/build_generated.py` (writes `generated/r6qe69/` with recomp.py; needs
   [decomp-toolkit](https://github.com/encounter/decomp-toolkit)'s `symbols.txt` for the
   disc's `main.dol` in `game/R6QE69/`) and `python tools/check_recompiler.py`.
   A new function analysis goes into the exe's table with `python tools/gen_func_table.py`.
4. `-DBKR_STATIC_GAME=ON` links `generated/` into the exe instead (Linux, call counting). That
   exe contains game code: keep it to yourself.

## Testing

`tools/run_test.ps1` runs the game minimized for a fixed time. Input scripts (`--script`)
drive it frame by frame and take screenshots; `tools/scripts/gen.py` builds them. TAS scripts
([docs/tas.md](docs/tas.md)) check values in game memory; `tools/tas/selftest.tas` checks the
TAS language on the first seconds of boot.

```
powershell -File tools/run_test.ps1 -Seconds 120 -GameArgs "--nobox --skip-launcher --mute --data ..\game\R6QE69 --script ..\tools\scripts\boot_press_a.txt"
```

Scripts that save the game should get a save folder of their own (`--nand <folder>`), so they
don't overwrite your saves.

## Translations

The launcher and the settings menu follow the Language setting: English, German, French,
Spanish, Italian, Dutch or Japanese. **All of these translations were made with AI** and may
contain mistakes; the settings say so under Language. Corrections are welcome: the texts are
in `runtime/ui/translations.txt`, keyed by the English text. The game's own text is the
game's, in whichever language the disc has.

Japanese text uses Noto Sans JP (in `fonts/`, SIL Open Font License 1.1, its licence beside it).

## Credits

* **Made with AI.** This project was built with [Claude](https://claude.com/claude-code), an AI
  model by Anthropic, under the direction of Astryxx, who tested it on real hardware and
  played it through. Claude wrote most of the code changes, the tools, the documentation
  and all of the launcher and settings translations; please report anything that looks wrong.
* [BlackKnightRecomp](https://github.com/yunophilia/BlackKnightRecomp) and CastawayRecomp: the
  recompiler and most of the runtime this project started from.
* [Dolphin](https://dolphin-emu.org/): the reference for the Wii hardware, and the source of
  code the runtime adapts (GPL-2.0-or-later).
* [decomp-toolkit](https://github.com/encounter/decomp-toolkit): the function analysis of
  `main.dol`. [nod](https://github.com/encounter/nod): reading disc images.
* [Dear ImGui](https://github.com/ocornut/imgui) (MIT), [SDL3](https://github.com/libsdl-org/SDL)
  (zlib), [LLVM](https://llvm.org/) (the bundled clang and lld-link, Apache-2.0 with LLVM
  exceptions) and [Noto Sans JP](https://github.com/notofonts/noto-cjk) (SIL Open Font
  License 1.1).

## License

GPL-2.0-only (see `LICENSE`), as CastawayRecomp; the runtime contains code derived from Dolphin.

MySims Agents is a trademark of Electronic Arts; Wii is a trademark of Nintendo. This project
is not affiliated with or endorsed by either. It contains no game code or game data: you need
your own copy of the game.
