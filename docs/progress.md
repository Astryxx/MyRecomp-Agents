# Progress log

What works in MyRecomp - Agents, milestone by milestone. The project's working notes (outside
this repository) hold the details; this page is the summary.

## Fork and build
- [x] Recompiler and runtime forked from CastawayRecomp and retargeted to R6QE69 without an ELF:
      function starts from decomp-toolkit, names from the project's own reading of the game
      (23,476 functions, 219 jump tables)
- [x] Guest setjmp/longjmp, so Lua errors unwind as on a Wii
- [x] Wii Remote and Nunchuk input: pointer as sensor bar dots, Nunchuk stick, Wii Remote shake
- [x] Clean build with clang-cl

## Boot
- [x] Strap screen, EA logo and intro movies (THP), title screen, music
- [x] Movie decoding (hardware registers are CPU-wide, not per thread)
- [x] Dual-core GX: the draw-done interrupt is no longer acknowledged by the token handler
- [x] Video at 59.94 Hz (480p timing from the pixel clock), which also fixed the movie audio

## Core systems
- [x] Input: gamepads (SDL3), keyboard, mouse pointer, scripted input for tests; every game
      control mapped from the game's own button map
- [x] Saves: save, overwrite and load. A save Windows refuses (locked file, disk full) shows
      the game's own Wii message and an overlay note, and the old save is kept
- [x] Character speech, music and sound effects, checked by ear
- [x] HOME asks "Quit the game?" (the Wii HOME Menu is never shown); F2 resets the game
- [x] Game data is installed once from the player's disc image and checked at every start;
      a failed read stops with a clear message instead of the game's disc-error screen

## Gameplay
- [x] New game: Create-a-Sim, the story comic, the pizzeria cutscene, free play
- [x] Loading a save; the park and the first case
- [x] Graphics compared with Dolphin in all 8 worlds, about 20 interiors, the train map, the
      HQ computer and the Harrier flight. Fixed: blank Sim faces (texture coordinate scale)
      and the final TEV output register (Harrier cockpit sky and dashboard)
- [x] Full playthrough: the whole story, driven by script (`tools/g3_play.py`), from the first
      case to the ending, the credits and post-game free play, with no crashes or errors; the
      parts it skipped (puzzles, bosses, minigames, travel) played by hand
- [x] Graphics across the story compared with Dolphin: saves from each story phase, the
      credits, and the four minigames at the HQ arcade all match

## Polish and release
- [x] Settings in the launcher and in game (F1): resolution 1x-6x, window size, fullscreen,
      VSync, 16:9 or 4:3 (the game renders widescreen natively), anisotropic filtering,
      console copy filter (off by default), HD texture packs, key bindings
- [x] 60 fps option (F1 > Frame rate): the game's own frame limiter set to 16.67 ms; game time,
      walking speed and menu animation keep their speed. A renderer fix (transform buffer
      uploads) keeps busy scenes at 60
- [x] Low-end hardware: holds 30 fps (and 60 at 1x) limited to 2 CPU cores or on a small
      integrated GPU. The game's frame limiter sleeps instead of spinning, and the game thread runs
      at high priority so audio stays clean on few cores
- [x] No game code in the release: the exe recompiles the player's own `main.dol` and builds
      the game DLL with the bundled clang on first start (23 s on 16 threads), as the City Folk
      recompilation does. The exe's recompiler writes the same code as `tools/recomp.py` (all
      197 files identical); speed is unchanged against the old exe with the code linked in
- [x] Package: `tools/package.ps1` builds the player zip (exe, SDL3, compiler, shader cache; no
      game files, no game code). Tested from a fresh folder with a bare environment (no Visual
      Studio): install, game build, boot. Plain messages for common first-start mistakes
- [x] Comfort features in the style of the City Folk recompilation: frame-rate counter (corner
      and size), master volume, menu size, a "Press F1" hint, Quick start (main menu in about
      14 s), and save import/export with Dolphin (with backups)
- [x] 60 fps: a new game no longer goes black after the opening comic (a race between the
      cutscene closing and the world change; fades and the world change now keep the Wii's
      timing at 60 fps)
- [x] Europe (`R5XP69`) and Japan (`R5XJ13`): install, build, boot, a new game to the first
      save; the European game's PAL mode (50 Hz) option
- [x] Anti-aliasing (MSAA 2x-8x) and an Auto internal resolution that follows the window
- [x] Update check (GitHub releases; nothing is downloaded by itself), Skip the launcher,
      sound capture for bug reports
- [x] Real controllers, tested by hand: a Wii Remote with Nunchuk (paired from the game's
      settings, pointing with a real sensor bar, rumble, reconnecting), Xbox controllers
      (wired and wireless, plugged in and out while playing) and a phone as a DSU motion
      controller
- [ ] First release (see [release.md](release.md))
