# Android

The Android version uses the same runtime as the PC versions, with the libraries of the
[Linux version](linux.md): DXVK-native draws with Vulkan, vkd3d compiles the shaders, and SDL3 gives
the window, the input and the sound. The app is for ARM64 phones with Android 11 or later. DXVK
needs a Vulkan 1.3 driver: the phone's own driver, or Turnip, the open Vulkan driver for Adreno
GPUs, which the app includes (see [GPU driver](#gpu-driver)).

**Status: not tested on a phone yet.** The first test phone has an Adreno 710 GPU and Android 15.
Its own driver reports Vulkan 1.1, so the app uses Turnip there.

A phone cannot build the game code. The PC version builds it from your disc and writes it into a
file that you move to the phone. The app contains no game code and no game data.

## Install and play

You need:

- The PC version (Windows or Linux) of the same release as the app, with the game installed.
- Your disc image: `.iso`, `.wbfs`, `.rvz`, `.wia`, `.ciso`, `.gcz` or `.nfs`.
- The APK of the app: `MyRecompAgents-<version>-arm64-debug.apk`.
- Free space on the phone: about 2.2 GB for the installed game, and room for the disc image while
  you install.

You do not need a USB cable or adb. The app takes the disc image and the game code through
Android's file picker.

### Install without a USB cable

1. On the PC, build the game code for Android. In the launcher, open **Android** and press
   **Build game code for Android**. Or start the program with this command:

   ```
   MyRecompAgents --build-module --target android-arm64
   ```

   The result is `MyRecompAgents-<game ID>-android-arm64.mrmodule` (for example
   `MyRecompAgents-R6QE69-android-arm64.mrmodule`) in the data folder of the PC version:
   `%LOCALAPPDATA%\MyRecompAgents` on Windows (the program folder for a portable installation),
   `~/.local/share/MyRecompAgents` on Linux. The launcher shows the full path when the build is
   done.
2. Move the APK, the `.mrmodule` file and the disc image to the phone. A cloud drive works, and so
   does a chat app or a browser download. Download the files to the phone's own storage, for
   example to the Download folder. Do not select them in a cloud app's folder in the file picker:
   some cloud apps give the file only as a stream, and the app cannot install a disc image from a
   stream. An RVZ disc image is the smaller choice (see
   [A smaller disc image](#a-smaller-disc-image)).
3. On the phone, open the APK in the app that has it (the cloud drive, the file manager or the
   browser). Android asks whether this app can install apps: allow it, then install.
4. Start the app. On the home page:
   1. Press **Install from disc image...** and select the disc image in the phone's storage.
   2. Press **Import game code...** and select the `.mrmodule` file.
   3. Press **Play**.

   If the app says that the file is incomplete or damaged, download it to the phone again: the
   download stopped early or changed the file. The app keeps the game code that it has until a
   new file is complete and correct.
5. You can now delete the disc image and the `.mrmodule` file from the phone (and from the cloud
   drive). The app keeps its own copies of the game data and the game code.

### A smaller disc image

An RVZ disc image holds the same data in less space. Dolphin's DolphinTool converts an ISO without
loss:

```
DolphinTool convert -i game.iso -o game.rvz -f rvz -b 131072 -c zstd -l 5
```

Dolphin's game list does the same with **Convert File...**. For the USA disc the RVZ is 1.84 GB
instead of 4.7 GB, and the install from it gives the same 837 files, byte for byte.

### Install with USB or adb (optional)

With a USB cable you can copy the files into the [exchange folder](#folders) instead of selecting
them:

1. Install the APK with `adb install MyRecompAgents-<version>-arm64-debug.apk`, or copy it to the
   phone and open it there.
2. Start the app once and close it. Android then makes the exchange folder.
3. Copy the disc image and the `.mrmodule` file into the exchange folder with the file manager of
   the PC, or with adb:

   ```
   adb push MySimsAgents.rvz MyRecompAgents-R6QE69-android-arm64.mrmodule /sdcard/Android/data/io.github.astryxx.myrecompagents/files/
   ```

4. Start the app. The launcher finds the disc image and the game code file in the exchange folder.
   Install the game from the disc image, let the launcher import the game code, then press
   **Play**.

### Updates

Build the game code with the PC version of the same release as the app. The app checks the file: it
refuses game code from a different disc or a different release, and a file whose content does not
match its SHA-1. After an update of the app, build the game code again with the new PC version and
import it. The app refuses `.mrmodule` files of an older format (version 1, without the SHA-1):
build them again with the PC version of the same release.

Android installs a new APK over the old one only if both have the same signing key. If Android
refuses the update, do not uninstall the app before you keep your saves: uninstalling deletes them.

### Folders

| Folder | Path on the phone | Contents |
|---|---|---|
| Data folder | `/data/user/0/io.github.astryxx.myrecompagents/files` (only the app can read it) | `config.ini`, saves (`nand/`), game code (`module/`), game data, shader cache |
| Exchange folder | `Android/data/io.github.astryxx.myrecompagents/files` in the phone's storage | `MyRecompAgents.log`, the DXVK logs, `bug_reports/`, `audio_captures/`, `screenshots/`, texture packs in `textures/<game ID>/` (for example `textures/R6QE69/`), and the disc images and game code files that you copy over USB |

The launcher calls the second folder **Exchange folder** and shows its path. Since Android 11, file
managers on the phone cannot open it: only a PC over USB (or adb) reaches it. To get a log off the
phone without USB, make a bug report (see [Logs and bug reports](#logs-and-bug-reports)).

Android deletes both folders when you uninstall the app, and your saves with them.

## Logs and bug reports

To report a problem:

1. Press **Make a bug report**: in the launcher under **Settings > System**, or in the game in the
   settings (the Back button or the Back gesture opens them) under **System**. Select **Include my
   saves** first if the problem happens in one place of the game.
2. Android's save dialog opens. Save the file, for example in Downloads or on a cloud drive.
3. Send the file with a few words on what happened.

The bug report is one zip file. It holds the logs of the last two sessions, the settings, and the
phone's GPU and GPU driver. It holds your saves only if you select **Include my saves**.

- After a crash, the next start of the app offers the bug report.
- The message of a fatal error has a **Save bug report** button.

The app writes these files to the exchange folder:

- `MyRecompAgents.log`: the test of the phone's driver, the driver that the app uses, and the game's
  log.
- The DXVK logs: the files whose names end in `_dxgi.log` and `_d3d11.log`.
- `bug_reports/`: a copy of each bug report.

With USB debugging, `adb logcat` also shows the messages of Android, of libadrenotools (tag
`hook_impl`) and of Turnip.

## GPU driver

DXVK 3.1.1 needs Vulkan 1.3 and a long list of extensions and features, for example
`VK_KHR_maintenance5`, `VK_KHR_maintenance6`, `VK_EXT_robustness2`, geometry shaders and BC
textures. Many phones have an older driver. So the app includes Turnip from Mesa 26.3.2
(`libvulkan_freedreno.so`), and libadrenotools loads it in place of the phone's driver.

At the start, the app tests the phone's driver and writes the result to the log. Then it chooses the
driver with the **GPU driver** setting (Settings > Video):

| Setting | Driver |
|---|---|
| Automatic (default) | The phone's driver if it has all that DXVK needs, else Turnip on Adreno GPUs. On other GPUs the phone's driver |
| Turnip (included) | Always Turnip. If Turnip cannot start (for example on a GPU that is not an Adreno), the app uses the phone's driver |
| Phone's driver | Always the phone's driver |

The switch **Turnip: render in system memory** makes Turnip render without the tile memory of the
GPU (`TU_DEBUG=sysmem`). It is slower. Try it if the picture has errors with Turnip: people who build
Turnip for phones suggest it for the Adreno 710. The app greys out the switch when **GPU driver** is
**Phone's driver**.

Under the two settings, the app shows the driver in use, the GPU and the driver version, and what
the driver lacks for DXVK.

The app chooses the driver once per start. A change of the two settings takes effect at the next
start of the app.

When the graphics cannot start, the app changes the driver settings for the next start and says
so in a message. When the app crashes or hangs before its first picture, the next start changes
them the same way and says so above **Play**. The steps:

- Turnip fails and the phone's driver has what DXVK needs: the next start uses the phone's driver.
- Turnip fails and the phone's driver does not have what DXVK needs: the next start turns on
  **Turnip: render in system memory**. If that is already on, nothing is left to try.
- The phone's driver fails on an Adreno GPU: the next start uses Turnip (**Automatic** when the
  automatic choice is Turnip).

A fatal error that is not a graphics error (for example, unreadable game data) does not change the
driver.

### Which phones can work

- Phones with an Adreno GPU that Turnip 26.3.2 supports: the Adreno 6xx and 7xx series and some
  newer Adreno GPUs (the list is in Mesa's `src/freedreno/common/freedreno_devices.py`). Not every
  one is tested.
- Any phone whose own driver has Vulkan 1.3 and all that DXVK 3.1.1 needs: Automatic then keeps that
  driver. Many Mali and PowerVR drivers lack some of it, for example geometry shaders or BC textures.

To check a phone, start the app and read the lines that start with `GPU driver:` in
`MyRecompAgents.log` (in a bug report, or in the exchange folder over USB). They name the GPU, the
driver version and what the driver lacks for DXVK.

## Build

Build in Linux or WSL 2 (x86-64). You need:

- The packages of the Linux build ([linux.md](linux.md)), `unzip`, and a JDK 17
  (Ubuntu: `openjdk-17-jdk-headless`).
- For Turnip: bison, flex, glslang 12.2 or later, and the Python modules mako, yaml and packaging
  (Ubuntu: `bison flex glslang-tools python3-mako python3-yaml python3-packaging`).
- The Android SDK in `~/android-sdk` (or `ANDROID_HOME`) with NDK 28.2.13676358, platform 35,
  build-tools 35.0.0 and platform-tools. With the command-line tools:

  ```
  sdkmanager "platforms;android-35" "build-tools;35.0.0" "ndk;28.2.13676358" "platform-tools"
  ```

- rustup (https://rustup.rs), for nod.

Then run:

```
sh tools/build_android.sh
```

The script does these steps:

1. It builds the dependencies into `~/myrecomp-deps-android/prefix` if they are missing: SDL 3.4.16,
   DXVK 3.1.1, vkd3d 2.1, nod v2.0.0-alpha.12, libadrenotools (commit 8fae8ce2, with
   liblinkernsbypass aa397589) and Turnip (Mesa 26.3.2). It downloads their source code and checks
   each download (SHA-256 or Git commit). rustup installs Rust 1.93.1 and its Android target for nod.
2. It builds the runtime (`libmain.so`) with the NDK in `~/myrecomp-android-build/runtime`. The
   runtime links libadrenotools.
3. It makes the Gradle project in `~/myrecomp-android-build/gradle` from `android/`. It adds the Java
   code of SDL and the Gradle wrapper (both from the SDL source), the libraries (stripped) and the
   shipped files (fonts, licenses and notices) with `assets/manifest.txt`. The notices go to
   `assets/licenses/NOTICES.txt`, next to the license folders that their text names.
4. Gradle builds the debug APK. At the first build, Gradle downloads its distribution and the
   Android Gradle Plugin. Then the script checks the APK.

The result is `out/android/MyRecompAgents-<version>-arm64-debug.apk`. `BKR_VERSION` sets the
version (default `dev`). `RECOMP_ANDROID_DEPS_DIR` and `RECOMP_ANDROID_BUILD_DIR` change the two
folders. The script reads the source code from the repository folder; you can give a different
repository folder as the argument. To build a dependency again, delete its files in the prefix.

The debug APK has the debug key in `~/.android/debug.keystore`. Android installs a new build over an
old build only if both have the same key. A release version `vX.Y.Z` gives the version code
X*10000 + Y*100 + Z, other versions give 1. To install a `dev` build over a release build, use
`adb install -r -d`.

### Checks

The script stops when one of these checks fails:

- Each library in the APK has 16 KiB alignment, for phones with 16 KiB memory pages.
- Each library needs only libraries of the APK and public libraries of Android. Turnip also needs
  `libhardware.so` and `libsync.so`: libadrenotools loads it in the linker namespace of the
  phone's drivers, which reaches them.
- `libmain.so` contains no game code.
- The two DXVK libraries export `dxvk_android_set_vulkan_proc`, the function of the Android patch.
- The APK contains all the libraries, its manifest has `extractNativeLibs=true`, and
  `zipalign -c -P 16 4` accepts it.

### Notes

- **Compiler for the game code.** The PC version builds Android game code only with its bundled
  compiler at LLVM 23. The Android target names that version (`kAndroidArm64.llvmMajor` in
  `runtime/module/module.cpp`): after an update of the bundled LLVM, a developer changes that
  number.
- **Line ends.** The key of Android game code hashes the text files with LF line ends. So an APK
  built from a Linux clone and a PC program from a Windows checkout (`core.autocrlf=true`) agree on
  the key.
- **DXVK patch.** `tools/android/dxvk-android.patch` changes DXVK for Android: it opens SDL3 as
  `libSDL3.so` (the name on Android), makes the window surface from the Android window with
  `vkCreateAndroidSurfaceKHR`, takes the Vulkan driver of the app through
  `dxvk_android_set_vulkan_proc`, and accepts `VK_SUBOPTIMAL_KHR` (a landscape picture on a
  portrait screen). The script applies it with `git apply` to a clean DXVK tree, and it builds DXVK
  again when the patch changes (the SHA-256 of the patch is in
  `prefix/share/myrecomp/dxvk-android.patch.sha256`). `.gitattributes` keeps `*.patch` files at LF
  line ends, and the script removes CR characters too.
- **Libraries as files.** `android/app/build.gradle` has `useLegacyPackaging = true`, so Android
  extracts the libraries to the app's library folder. libadrenotools loads Turnip and its two hook
  libraries (`libhook_impl.so`, `libmain_hook.so`) from there.
- **Turnip build.** Mesa builds with the options of `tools/build_android.sh` (KGSL, only the Vulkan
  driver). The logs are `mesa-configure.log` and `mesa-build.log` in the dependency folder.
- **Assets.** At the start, the runtime copies the files of `assets/manifest.txt` to
  `<data folder>/app/` when any line of the manifest changes: the first line
  (`version <version> files-sha256:<hash>`, a hash over the names and contents of the files) or
  the list of files. Files that only the old manifest names are deleted. A changed font or license
  file changes the hash, so the next start copies the files again.
- **Code.** Android loads code only from the APK and from the data folder. The runtime copies the
  imported game code to `<data folder>/module/` and loads it from there.
- **The `.mrmodule` format.** One ASCII line, then the `.so`:
  `MRMODULE 2 <game ID> android-arm64 <key> <size of the .so> <SHA-1 of the .so>`. The key and the
  SHA-1 are 40 lowercase hex digits. The import writes the `.so` to a temporary file, checks its
  size, its ELF header and its SHA-1, writes it to the disk (fsync), and only then replaces the old
  module and its `.key`.
- **Updates.** The app has no update check: the HTTP client of the update check exists only in the
  PC versions. The settings show no Updates section on Android.
- **Floating point.** The runtime and the game module use `-fsigned-char -ffp-contract=off` on ARM64,
  so the results match the x86-64 builds.
- **Crashes.** `~/myrecomp-android-build/runtime/libmain.so` keeps its symbols. Use it with
  `ndk-stack` and the output of `adb logcat`.
- **Icon.** `android/make_icons.py` makes `android/app/src/main/res/mipmap-*/ic_launcher.png` from
  `packaging/MyRecompAgents.ico`.
