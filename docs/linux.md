# Linux and Steam Deck

The Linux version uses the same runtime as the Windows version. These libraries replace the parts of
Windows:

| Part | Windows | Linux |
|---|---|---|
| Graphics | Direct3D 11 | Direct3D 11 on Vulkan, with [DXVK-native](https://github.com/doitsujin/dxvk) |
| Shader compiler | `d3dcompiler_47.dll` | [vkd3d](https://gitlab.winehq.org/wine/vkd3d) |
| Window, input, sound | SDL3 | SDL3 |
| Game module | `module/R6QE69.dll` | `module/R6QE69.so` |

**Status: tested in WSL 2 only** (Ubuntu 26.04, x86-64), with the Vulkan software driver of Mesa
(lavapipe), Xvfb and no sound device. Nobody has tested a Linux PC with a graphics card or a Steam
Deck yet. Results of 2026-12-10:

- The program builds with clang 21 and with GCC 14. At the first start, it builds the game module in
  22 to 38 s (197 files, 16 compilers at once).
- The installer installs the USA disc image, and its check finds all files intact.
- The TAS self-test passes in 6 of 6 runs.
- A new game gets through Create-a-Sim, the story comic and the pizzeria to "Save successful", and
  the save writes all four files. The load test then loads that save, and the park cutscene plays.
- The package of `tools/package_linux.sh` runs from a new folder with a new data folder. It uses only
  its own libraries and its own compiler (LLVM 23.1.7), and the self-test passes. This is true for
  the package of the normal build and for the package of the release build (`tools/build_sniper.sh`).
- The program and the libraries of the release build also run on glibc 2.31, in the container of
  the build. There, they load and compile the shader cache.
- The software driver gives 25 to 30 fps in the game and 60 fps in the menus.

A release package needs glibc 2.34 or later. See [Package](#package).

## Build

1. Install the system packages (Ubuntu names):

   ```
   sudo apt-get install clang lld cmake ninja-build python3 git curl meson glslang-tools \
       libvulkan-dev spirv-headers bison flex autoconf automake libtool pkg-config libsdl3-dev \
       libjson-perl patchelf
   ```

2. Run `sh tools/linux_deps.sh`. It builds DXVK-native 3.1.1 and vkd3d 2.1 into
   `~/myrecomp-deps/prefix`. For a different folder, configure with `-DRECOMP_DEPS=<folder>`.
3. Run `cmake --preset linux-clang`, then `ninja -C build/linux-clang`.

The result is `out/linux/MyRecompAgents`. `out/linux/llvm/bin` contains links to the clang and the
ld.lld of your system. The program uses them to build the game module at the first start.

### Release build

A program needs the glibc of the system that built it, or a newer one. For a release, build in
Valve's Steam Runtime 3 "sniper" SDK (Debian 11, glibc 2.31). You need rootless podman (Ubuntu:
`sudo apt-get install podman`), and the repository must be in your home folder:

```
sh tools/build_sniper.sh
```

At the first start, podman downloads the SDK image (1.4 GB). In the container, the script builds
SDL 3.4.16, DXVK and vkd3d in `~/myrecomp-deps-sniper`, and the program with GCC 14 in
`build/linux-sniper`. The result is `out/linux-sniper/MyRecompAgents`.

- GCC 14 links its C++ library statically. The program thus does not need the libstdc++ of the
  player's system, and it exports no libstdc++ symbols.
- The SDL3 of the SDK needs X11, Wayland, PulseAudio, ALSA and libdecor at load time. The SDL3
  built from source loads these libraries only when it uses them.

## Install and play

1. Start `MyRecompAgents`.
2. Press **Install from disc image...** and select your disc image.
3. Wait while the launcher builds the game.
4. Press **Play**.

The data folder is `$XDG_DATA_HOME/MyRecompAgents`. The default is `~/.local/share/MyRecompAgents`.

The Linux version cannot pair a Wii Remote or install updates. Use the Bluetooth tools of your system
to pair a Wii Remote.

## Steam Deck

The Steam Deck uses the Linux package.

1. In Desktop Mode, extract the package into your home folder.
2. Start `MyRecompAgents` and install the game data.
3. In Steam, select **Games > Add a Non-Steam Game to My Library** and select `MyRecompAgents`. Do not
   set a compatibility tool.
4. Return to Gaming Mode and start the game from your library.

The controls of the Steam Deck operate as a gamepad. For motion control, use SteamDeckGyroDSU and
**F1 > Input > Motion controller (DSU)**.

Do these checks on a Steam Deck before a release:

- The launcher, the file dialog and the settings work with the controls of the Deck.
- The picture is correct on the 1280 x 800 screen.
- The frame rate stays at 30 fps and at 60 fps.
- The game continues without errors after sleep.
- Sound and rumble work.

## Package

`tools/package_linux.sh` makes `dist/MyRecompAgents-<version>-linux-x86_64.tar.gz` and its checksum
file. It needs `patchelf` and an official LLVM release for Linux:

```
BKR_LLVM_DIR=<LLVM folder>/bin sh tools/package_linux.sh dev
```

For a release, package the release build:

```
RECOMP_DEPS_DIR=~/myrecomp-deps-sniper BKR_BUILD_DIR=build/linux-sniper BKR_OUT_DIR=out/linux-sniper \
    BKR_LLVM_DIR=<LLVM folder>/bin sh tools/package_linux.sh v1.1.0
```

The package contains the program, the libraries in `lib/`, the compiler in `llvm/`, the fonts and the
compiled shaders. `licenses/` contains the licenses of DXVK, vkd3d, SDL3, Dear ImGui and nod (with
the Rust crates and the C libraries in nod), and the source code of vkd3d (LGPL). `licenses/NOTICES.txt`
(`packaging/NOTICES-linux.txt`) has the notices for code from other projects in the program, the
libraries and the compiler. It describes the release build: for a release version (`v1.2.3`) the
script requires SDL 3.4.16 from `RECOMP_DEPS_DIR` and LLVM 23.1.7. The package contains
no game code and no game data. The script stops if the program was built with `BKR_STATIC_GAME`, and
it gets the shader keys from `data/shadercache` or `out/shadercache` (copy them from a Windows build
if necessary).

The target system needs a Vulkan driver, glibc 2.34 or later, the libstdc++ of GCC 12 or later, and
zlib. The bundled LLVM sets this minimum: the program and the libraries of the release build need
only glibc 2.30. Ubuntu 22.04, Debian 12, Fedora 36 and later have these. The Steam Deck with a
current SteamOS has glibc 2.41.

A package of a normal build needs the glibc of its build system, and the script refuses it for a
release version (`vX.Y.Z` without a suffix). Each new glibc gives new versions to
some functions (for example the C23 forms of `strtoul` and `sscanf` in 2.38, and `atan2f` and `sqrtf`
in 2.43), and a program built with it needs them. A package from Ubuntu 26.04 thus needs glibc 2.43.

## Test without a display

`tools/run_test_linux.sh` runs the game with Xvfb and the Vulkan software driver of Mesa. Install
`xvfb` and `mesa-vulkan-drivers` first. The first argument is the time limit in seconds:

```
sh tools/run_test_linux.sh 300 --nobox --skip-launcher --mute --scale 1 \
    --data ../../game/R6QE69 --nand /tmp/myrecomp_nand --script ../../tools/scripts/new_game.txt
```

Input scripts count video fields, and the video fields keep real time. If the renderer cannot keep the
frame rate, the game falls behind the script, and the input arrives on the wrong screen. The software
driver compiles each shader at its first use, so the first run is the slowest. For a TAS script, use
`until` to wait for a state of the game.

## Implementation notes

- **Window system.** DXVK-native needs the environment variable `DXVK_WSI_DRIVER`. The program sets it
  to `SDL3` if it is not set.
- **Calling convention.** vkd3d uses the Windows x64 calling convention (`ms_abi`). The headers of
  DXVK-native use the System V convention. `runtime/gx/d3dcompiler_posix.cpp` converts the calls and
  the results.
- **Platform files.** CMake builds `*_win32.cpp` only for Windows and `*_posix.cpp` only for other
  systems. `runtime/kernel/host.h` contains the small services that the two platforms share.
  `runtime/compat.h` supplies the functions of the Microsoft C library.
- **Guest memory** uses `memfd_create` and `mmap`. **Fibers** use `ucontext`. **Crash reports** use
  signal handlers.
- **Texture packs.** The program also searches the folders of Dolphin:
  `$XDG_DATA_HOME/dolphin-emu`, `~/.local/share/dolphin-emu` and `~/.dolphin-emu`.
