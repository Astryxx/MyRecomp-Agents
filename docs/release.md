# Release procedure

## Contents of a release

A release contains no game code and no game data. The program builds the game on the player's PC from
the player's disc image.

| File | Description |
|---|---|
| `MyRecompAgents.exe` | The runtime, the launcher and the recompiler |
| `SDL3.dll` | Windows, gamepads and sound (zlib license) |
| `llvm/bin/clang.exe`, `llvm/bin/lld-link.exe` | The compiler that builds the game: the official LLVM 23.1.7 release (Apache-2.0 with LLVM exceptions) |
| `llvm/LLVM-LICENSE.TXT` | The license of LLVM |
| `fonts/` | Noto Sans JP, the Japanese font of the launcher, and its license (SIL Open Font License 1.1) |
| `licenses/` | The licenses of Dear ImGui, SDL3 and nod. `licenses/nod/LICENSES.txt` also has the licenses of the Rust crates and the C libraries in nod (`packaging/nod-LICENSES.txt`). `licenses/NOTICES.txt` has the notices for code from other projects in the program, `SDL3.dll` and the LLVM binaries (`packaging/NOTICES-windows.txt`). |
| `shadercache/` | Compiled Direct3D shaders from the shader generator of this project |
| `README.md`, `LICENSE`, `HOW TO PLAY.txt` | Documentation |

At the first start, the launcher does these steps:

1. It copies the game data from the disc image into `game/` (2.2 GB).
2. It recompiles `sys/main.dol` to C++. This takes less than one second.
3. It compiles the C++ code and links it into `module/R6QE69.dll`. This takes 23 s with 16 CPU threads,
   47 s with 4 cores and 89 s with 2 cores.
4. It deletes the C++ code.

`module/R6QE69.key` identifies the inputs of the DLL: the recompiler, the compiler, `main.dol` and the
list of overrides. If one of them changes, the launcher builds the DLL again.

The player does not install Visual Studio, Python or the Windows SDK. The program uses only DLLs that
are part of Windows 10 and 11.

The repository contains a function table for each disc (`runtime/module/functions_*.inc`). The table
has addresses, sizes and jump targets. It has no instructions and no names.

**Do not publish a build with `BKR_STATIC_GAME=ON`.** Such a build contains game code. The packaging
scripts refuse it.

## Version numbers

| Version | Use |
|---|---|
| `v1.0.0` | The first public release |
| `v1.0.1` and later | Corrections |
| `v1.1.0` and later | New functions |
| `v1.0.0-beta.1` and later | Test versions. The update check treats a beta as older than the release with the same number. |

A beta does not need a commit or a tag. Set the version in the environment:

```
set BKR_VERSION=v1.0.0-beta.1
tools\dev_build.bat
powershell -ExecutionPolicy Bypass -File tools\package.ps1 -Version v1.0.0-beta.1
```

If you put a beta on GitHub, mark it as a pre-release.

## Procedure

1. **Select the compiler.** Set the environment variable `BKR_LLVM_DIR` to `<LLVM>\bin`. The first
   configure of `tools\dev_build.bat` gives it to CMake. Use an official LLVM release, and compare
   the download with its digest and its attestation on GitHub. `package.ps1` refuses the clang of
   Visual Studio. If `NOD_VERSION` in `CMakeLists.txt` changed, make
   `packaging/nod-LICENSES.txt` again with `tools/nod_licenses.py` (the script tells you how).
   `packaging/NOTICES-windows.txt` and `packaging/NOTICES-linux.txt` describe these versions:
   LLVM 23.1.7, SDL 3.4.16, DXVK 3.1.1, vkd3d 2.1, Dear ImGui 1.92.9b (its fonts), the Rust standard
   library of the nod build, the MSVC STL and the UCRT of Windows SDK 10.0.26100, the GCC 14
   libstdc++ and the PipeWire and wayland-scanner versions of the sniper SDK image of
   `tools/build_sniper.sh`, and the FXAA and CAS code in `runtime/gx/postfx.cpp`. If one of these
   changes, check the notices of the new version and correct the file. `package.ps1`
   refuses a clang other than 23.1.7.
2. **Tag the commit.** Use the version number as the name of the tag. Do not set
   `BKR_VERSION`. The launcher gets its version from the tag.
3. **Build.** Clone the tag into a new folder next to the working checkout, so that the tools find
   the extracted disc in `..\extracted` and the symbols in `..\dtk`. Then run `tools\dev_build.bat`
   in the new folder.
4. **Check the recompiler.** Run `python tools\build_generated.py`, then
   `python tools\check_recompiler.py`. The result must be 0 different files.
5. **Check the settings:**
   - Frame rate: 30, 60 and 120 fps
   - Widescreen: on and off
   - Internal resolution: Auto and one fixed value
   - Fullscreen: on and off
6. **Package.** Run `powershell -ExecutionPolicy Bypass -File tools\package.ps1 -Version <version>`. It
   writes the zip file and its `.sha256` file to `dist\`.
7. **Test the zip file as a player:**
   - Extract it into a new folder. Remove the variables of Visual Studio, and set PATH to the Windows
     folders only. Set `BKR_DATA_HOME` to an empty folder.
   - Install the game from a disc image and let the launcher build it.
   - Start a new game, save it and load it. `tools/scripts/new_game.txt` and `load_game.txt` do this.
   - Do the installation with each of the three discs.
   - Select the disc image one time in the file dialog.
   - Start the program from inside the zip file. It must tell you to extract the files.
8. **Write the release notes.** Use [progress.md](progress.md) and the list of known problems below.
9. **Publish.** Get the approval of the project owner first. Upload the zip file and the `.sha256`
   file, and do not change their names. The updater downloads
   `releases/download/<tag>/MyRecompAgents-<tag>-windows-x64.zip` and compares it with the checksum.

The GPL-2.0 license requires that the source code is available. The tagged repository meets this
requirement.

## Known problems

- **Integrated graphics.** Testers saw stutter on a laptop with Intel Iris Xe graphics, also at the
  lowest resolution. The cause is not known.
- **AMD Radeon integrated graphics.** On one PC with an additional NVIDIA card, the AMD driver
  (32.0.21036.18) stops responding after some seconds of play. The game shows a message and closes.
  The dedicated card of the same PC does not have this problem. The cause is not known.
- **Wii Remote.** The pairing function works on Windows only.
- **DSU apps.** Some apps send inverted sticks, for example DSUController. Use **Invert the sticks' up
  and down** in **F1 > Input**.
- **Linux.** The Linux version was tested only in WSL 2, with a software graphics driver. Nobody has
  tested it on a PC with a graphics card or on a Steam Deck. See [linux.md](linux.md).
- **Debug tools.** A world change from an interior with the debug tools can cause a crash. This does
  not occur in normal play.
