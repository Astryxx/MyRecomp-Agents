# MyRecomp - Agents

MyRecomp - Agents is a static recompilation of **MySims Agents** (Wii, EA, 2009) for Windows x64.
It translates the PowerPC code of the game to C++ and compiles it to native code. A runtime
replaces the Wii hardware and the Wii system software.

**You must own the game.** This repository and the release zip contain no game code and no game
files. The program builds the game on your PC from your own disc image.

| Supported disc | Game ID | Revision |
|---|---|---|
| USA | `R6QE69` | 0 |
| Europe | `R5XP69` | 0 |
| Japan (*Boku to Sim no Machi Agent*) | `R5XJ13` | 0 |

**Status:** the game is playable from start to finish. A full playthrough reached the ending, the
credits and the free play after the story without a crash. The graphics match Dolphin in all 8
worlds, about 20 interiors, the credits and the four minigames. [docs/progress.md](docs/progress.md)
lists what works.

## Contents

- [Installation](#installation)
- [Controls](#controls)
- [Settings](#settings)
- [Wii Remotes and motion controllers](#wii-remotes-and-motion-controllers)
- [How it works](#how-it-works)
- [Building from source](#building-from-source)
- [Testing](#testing)
- [Translations](#translations)
- [Credits](#credits)
- [License](#license)

## Installation

You need Windows 10 or 11 (64-bit), a graphics card with Direct3D 11, and 2.2 GB of free disk space.

1. Extract the release zip into a folder that you own, for example Documents. Do not use Program
   Files.
2. Start `MyRecompAgents.exe`.
3. Press **Install from disc image...** and select your disc image (ISO, RVZ, WIA or WBFS). The
   launcher copies the game data and checks it. You do not need the disc image after this step.
4. Wait while the launcher builds the game. This takes about one minute on most PCs. The launcher
   builds the game again only after an update.
5. Press **Play**.

**Check all game files** in the launcher checks the installed data again at any time.

### Data folder

The game writes all its files to one data folder, `%LOCALAPPDATA%\MyRecompAgents`:

| Item | Contents |
|---|---|
| `config.ini` | Settings |
| `nand/` | Saves, in the format of the Wii |
| `game/` | Installed game data |
| `module/` | The game code that the launcher built for your PC |
| `shadercache/` | Compiled shaders |
| `textures/` | HD texture packs |
| `screenshots/`, `bug_reports/`, `save_backups/` | Files that you make from the game |
| `MyRecompAgents.log` | Log of the last session |

To keep the data in the program folder, select **Portable install** in the launcher before you
install the game data. Use this option for a USB drive. **F1 > System > Open data folder** opens the
data folder.

## Controls

A virtual Wii Remote with a Nunchuk is always connected. You can change each key and button in
**F1 > Input**.

| Wii control | Function | Gamepad | Keyboard and mouse |
|---|---|---|---|
| Nunchuk stick | Walk; move the Create-a-Sim camera | Left stick | W A S D |
| Pointer | Point at objects and menus | Right stick | Mouse, or I J K L |
| A | Interact, select | A | Left mouse button, Space |
| B | Run (hold), cancel | B | Right mouse button, Left Shift, Backspace |
| Z | Jump | LB | Z |
| C | Center the camera | RB | C, middle mouse button (click) |
| D-pad | Gadget wheel, camera, menus | D-pad | Arrow keys |
| − | Pause (save, options, quit) | Back | Esc, Tab |
| + | Casebook; skip a cutscene | Start | Enter |
| 1 | Map | X | 1, M |
| 2 | Tasks | Y | 2, T |
| HOME | Quit the game | Guide, or Back + Start | H |
| Shake the Wii Remote | Swing, shake trees, forensics | RT | E |
| Shake the Nunchuk | Not used by this game | LT | Q |
| Reset button | Reset the game | Not assigned | F2 |

These functions are not on the Wii:

| Function | Gamepad | Keyboard and mouse |
|---|---|---|
| Open the settings | Left stick + right stick (click) | F1 |
| Switch between fullscreen and window | Not assigned | F11, Alt+Enter |
| Save a screenshot | Not assigned | F12 |
| Turn the camera | None | Hold the middle mouse button and move the mouse |
| Save the last 20 seconds of sound | None | Ctrl+Shift+A |

- **Pointer.** The mouse controls the pointer when you move it. After 8 seconds without input, the
  pointer leaves the screen.
- **Gamepads.** You can connect and disconnect gamepads during play. The gamepad that you used last
  controls the game.
- **Names.** When Create-a-Sim asks for a name, type it on your keyboard. Enter accepts the name and
  Esc cancels. If the language of the game is Japanese, use the pointer on the kana keyboard.

## Settings

The launcher and the F1 menu show the same settings. A change applies during play unless the table
tells you to restart.

### Display

| Setting | Default | Description |
|---|---|---|
| Fullscreen | Off | Borderless fullscreen. |
| Window size | 1280 x 720 | Size of the window when fullscreen is off. |
| VSync | Off | Synchronizes the picture with the monitor to prevent tearing. |
| Widescreen (16:9) | On | Uses the widescreen mode of the game. Off gives 4:3. |
| Fill ultrawide screens | Off | Shows more of the world on screens wider than 16:9, up to 32:9. The HUD, menus and cutscenes stay 16:9. |
| Field of view | 100% | Changes the camera angle during play, 75% to 150%. Cutscenes do not change. |
| Frame rate | 30 fps | 30, 60 or 120 fps. The game speed does not change. 120 fps needs a fast processor and a 120 Hz monitor. Restart necessary. |
| PAL mode (50 Hz) | Off | European disc only. Uses interlaced 50 Hz video as on a PAL television. Restart necessary. |
| Frame-rate counter | Off | Shows the frame rate in a corner of the screen. |

### Picture quality

| Setting | Default | Description |
|---|---|---|
| Internal resolution | Auto | Auto uses at least the size of the window. 1x (640 x 528) to 6x set a fixed resolution. Use 2x for a slow graphics card. |
| Lower it when the graphics card falls behind | On | Decreases the internal resolution when the graphics card cannot hold the frame rate, and increases it again later. |
| Anti-aliasing (MSAA) | Off | Smooths the edges of 3D objects: 2x, 4x or 8x. |
| Edge smoothing (FXAA) | Off | Smooths the edges that MSAA does not change. |
| Anisotropic filtering | Off | Makes textures sharper at flat angles. |
| Sharpening | Off | Sharpens the final picture, 0% to 100%. |
| Console copy filter | Off | Applies the vertical blend of the Wii. The game uses it only on its start screens. |
| HD texture packs | On | Loads packs in the Dolphin format from `textures/<game ID>/`. |
| Dump textures | Off | Saves each texture as a PNG file for texture pack authors. Applies to the current session only. |
| Compile shaders in the background | On | Prevents pauses when a new effect appears. An object can appear one frame late. |

### Sound

| Setting | Default | Description |
|---|---|---|
| Master volume | 100% | Volume of all sound. The Options menu of the game has separate volumes for music, effects and voices. |
| Output device | System default | If you disconnect the selected device, the game uses the system default until you connect it again. |
| Swap left and right | Off | Exchanges the left and right channels. |

### Input

| Setting | Default | Description |
|---|---|---|
| Rumble | On | Vibrates the gamepad or the Wii Remote. |
| Mouse camera | 100% | Speed of the mouse camera, 25% to 300%. Most places in the game have a fixed camera. |
| Use a real Wii Remote | On | Accepts a real Wii Remote and Nunchuk. |
| Pair a Wii Remote | | Connects a Wii Remote to the Bluetooth adapter of the PC (Windows only). |
| Sensor bar | Above | Position of the sensor bar, above or below the screen. |
| Use a DSU motion controller | Off | Accepts a motion controller or a phone through a DSU server. |
| Invert the sticks' up and down | Off | For DSU apps that send inverted sticks, for example DSUController. |

### Enhancements

These options change the game. All of them are off by default.

| Setting | Description |
|---|---|
| Unlock all minigames at the arcade | The arcade machine offers all puzzles. |
| Unlock everything | Uses the developer switch of the game. It unlocks all arcade puzzles and all build-mode items. |
| Travel to the story places after the story | Lets you return to Zoe's mansion, the temple and the ski lodge after the story. Use **Take off again** at the Harrier on the HQ roof, or the buttons in this tab. Go back to HQ before you turn this option off. |

### System

| Setting | Default | Description |
|---|---|---|
| Language | English | Language of the game, the launcher and the F1 menu. The European disc also asks for a language at each start. The Japanese disc is always in Japanese. Restart necessary for the text of the game. |
| Graphics card | High performance | Selects the dedicated or the integrated graphics card on a PC that has both. Restart necessary. |
| Graphics on a second CPU core | On | Keep this setting on. Off is for debugging. |
| Pause when the window is in the background | Off | Stops the game while a different window has the focus. |
| Quick start | Off | Skips the EA logo and the intro comic. The main menu opens after 14 seconds instead of 70. |
| Skip the launcher | Off | Starts the game without the launcher. Hold Shift at the start to open the launcher. |
| Check for updates at start | On | Looks for a new release on GitHub. The program downloads an update only when you tell it to. |
| Save data | | Imports saves from Dolphin and exports saves to Dolphin. The game makes a backup first. |
| Report a problem | | Makes a zip file with the logs, the settings and data about your PC. Attach this file to a bug report. |
| Menu size | 100% | Size of the F1 menu. |
| "Press F1" hint | On | Shows a hint at the start of the game. |

## Wii Remotes and motion controllers

### Wii Remote

The "Add a device" function of Windows cannot pair a Wii Remote, because it asks for a PIN. Pair the
Wii Remote from the game:

1. Open **F1 > Input > Wii Remote** and press **Pair a Wii Remote**.
2. Press the red SYNC button below the battery cover of the Wii Remote.

After this, press any button on the Wii Remote to connect it again.

You need a sensor bar for the pointer. Use a USB sensor bar, or the sensor bar of a Wii that is on.
If the Wii Remote does not see the sensor bar, the mouse and the right stick control the pointer.

A Mayflash DolphinBar in mode 4 also works. It does not need to be paired.

### DSU motion controllers

DSU is the protocol that Cemu and Dolphin use for motion controllers. These devices have DSU
servers:

| Device | DSU server |
|---|---|
| DualShock 4, DualSense | DS4Windows |
| Nintendo Switch controllers | BetterJoy |
| Steam Deck | SteamDeckGyroDSU |
| iPhone | DSUController |
| Android phone | DSUController, AndroidDSU |

1. Start the DSU server. Connect a phone to the same network as the PC. If iOS asks for local network
   access, allow it.
2. Open **F1 > Input > Motion controller (DSU)** and select **Use a DSU motion controller**.
3. Enter the address and the port that the server shows, for example `192.168.1.23:26760`.

Turn the controller to point. Shake it to shake the Wii Remote. The touchpad button centers the
pointer.

## How it works

```
Development:     main.dol + dtk symbols.txt ─► tools/analyze.py ─► function table (addresses only)

On a player's PC: main.dol ─► recompiler ─► C++ ─► clang and lld ─► module/R6QE69.dll ─► runtime
```

- **Recompiler** (`runtime/module/recompiler.cpp`). It decodes the instructions of the Broadway CPU,
  including paired singles, and writes one C++ function for each game function. `tools/recomp.py` is
  the reference version. `tools/check_recompiler.py` makes sure that both write the same code.
- **Game module** (`runtime/module/`). The bundled clang compiles the C++ code into a DLL without a C
  library. The DLL has no imports. The program gives it a table of runtime functions
  (`runtime/cpu/ppc_module_abi.h`). Memory access and calls between game functions stay in the DLL,
  so the code runs at the speed of statically linked code.
- **Runtime** (`runtime/`). The operating system of the Wii runs as recompiled code, with one host
  fiber for each thread. The runtime emulates the hardware registers and the IOS services
  (`/dev/di`, `/dev/fs`) at a high level. A separate thread draws the graphics with Direct3D 11. SDL3
  plays the sound.

### Differences from CastawayRecomp

This project is a fork of CastawayRecomp (The Sims 2: Castaway). That project got its recompiler and
most of its runtime from [BlackKnightRecomp](https://github.com/yunophilia/BlackKnightRecomp). The
two games use the same compiler, the same audio library and the same menu system. These parts are
different:

- **Function analysis.** The disc has no symbols. The function addresses come from
  [decomp-toolkit](https://github.com/encounter/decomp-toolkit): 23,476 functions and 219 jump tables.
  `tools/game_addrs.txt` lists the addresses that the runtime uses, for each disc.
- **setjmp and longjmp.** The game uses `longjmp` for each Lua error. The recompiler adds a host
  `setjmp` at these points (`runtime/kernel/guest_setjmp.cpp`).
- **Motion input.** The game calculates the pointer from the infrared camera of the Wii Remote. The
  runtime sends the pointer as two sensor bar dots (`runtime/input/motion.cpp`).
- **Controllers.** The runtime supports real Wii Remotes (`wiimote_real.cpp`, `wiimote_pair.cpp`) and
  DSU motion controllers (`dsu.cpp`).
- **Discs.** One program supports the three discs. Each disc has its own save folder.

## Building from source

Requirements:

- Windows 10 or later
- Visual Studio 2022 or later with the C++ workload and the "C++ Clang Compiler for Windows" component
- CMake 3.21 or later, and Ninja
- Python 3.10 or later, for the tools

The first configuration downloads [nod](https://github.com/encounter/nod),
[Dear ImGui](https://github.com/ocornut/imgui) and [SDL3](https://github.com/libsdl-org/SDL). CMake
checks the hash of each download.

1. Run `tools\dev_build.bat`. The result is `out\MyRecompAgents.exe`. The build also copies clang and
   lld-link to `out\llvm\bin`.
2. Start the program and install the game data. As an alternative, run
   `out\bkr_install <disc image> game\R6QE69`.
3. The program builds `out\module\R6QE69.dll` at the first start. To build only the module, run
   `MyRecompAgents.exe --build-module --data <folder>`.

[docs/linux.md](docs/linux.md) tells you how to build for Linux. [docs/release.md](docs/release.md)
tells you how to make a release.
[docs/android.md](docs/android.md) tells you how to build the Android app and play on a phone.

### Generated files

| After a change to | Run |
|---|---|
| `tools/recomp.py` or `runtime/module/recompiler.cpp` | Change the two files in the same way. Run `python tools/build_generated.py`, then `python tools/check_recompiler.py`. |
| The function analysis | `python tools/gen_func_table.py` |
| `tools/game_addrs.txt` | `python tools/game_addrs.py` |
| `runtime/lua/*.lua` | `python tools/gen_lua_chunks.py` |

`build_generated.py` needs `symbols.txt` from decomp-toolkit in `game/R6QE69/`.

The CMake option `BKR_STATIC_GAME` links the generated code into the program. A program that you build
with this option contains game code. Do not publish it.

## Testing

`tools/run_test.ps1` runs the game for a fixed time. Input scripts (`--script`) control the game and
save screenshots. [docs/tas.md](docs/tas.md) describes the scripts that check values in the memory of
the game.

```
powershell -File tools/run_test.ps1 -Seconds 120 -GameArgs "--nobox --skip-launcher --mute --data ..\game\R6QE69 --script ..\tools\scripts\boot_press_a.txt"
```

Use `--nand <folder>` with scripts that save the game. This protects your own saves.

When you start the program from a terminal, it prints its log there. PowerShell does not wait for the
program unless you add `| Out-Host`.

## Translations

The launcher and the F1 menu are available in English, German, French, Spanish, Italian, Dutch and
Japanese. **AI made all of these translations**, and they can contain errors. To correct a text, edit
`runtime/ui/translations.txt`. The text of the game itself comes from the disc.

## Credits

- **Made with AI.** Astryxx directed this project, tested it on real hardware and played the game to
  the end. [Claude](https://claude.com/claude-code), an AI model by Anthropic, wrote most of the code
  changes, the tools, the documentation and the translations.
- [BlackKnightRecomp](https://github.com/yunophilia/BlackKnightRecomp) and CastawayRecomp: the
  recompiler and most of the runtime.
- [Dolphin](https://dolphin-emu.org/): the reference for the Wii hardware, and the source of adapted
  code (GPL-2.0-or-later).
- [decomp-toolkit](https://github.com/encounter/decomp-toolkit): the function analysis.
- [nod](https://github.com/encounter/nod) (MIT): the disc image reader. `licenses/nod` in the package
  also has the licenses of the libraries in nod.
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT), [SDL3](https://github.com/libsdl-org/SDL)
  (zlib), [LLVM](https://llvm.org/) (Apache-2.0 with LLVM exceptions) and
  [Noto Sans JP](https://github.com/notofonts/noto-cjk) (SIL Open Font License 1.1).
- [DXVK](https://github.com/doitsujin/dxvk) (zlib) and [vkd3d](https://gitlab.winehq.org/wine/vkd3d)
  (LGPL-2.1-or-later): Direct3D 11 and the shader compiler of the Linux build.
- `licenses/NOTICES.txt` in the package has the notices for code from other projects in these
  files: the ProggyClean and ProggyForever fonts of Dear ImGui, FXAA 3.11 (NVIDIA, BSD-3-Clause) and
  AMD FidelityFX CAS (MIT) in the post-processing shaders, the Rust standard library in nod, and
  parts of SDL, DXVK, vkd3d, LLVM and the C and C++ runtime libraries.

## License

This project uses the GPL-2.0-only license, as CastawayRecomp does. See [LICENSE](LICENSE). The runtime
contains code from Dolphin.

MySims Agents is a trademark of Electronic Arts. Wii is a trademark of Nintendo. This project has no
connection with these companies, and they do not endorse it.
