# Progress

This page lists the completed work. [release.md](release.md) lists the known problems.

## Recompiler

- [x] Recompiler and runtime from CastawayRecomp, changed for a disc without symbols (23,476 functions,
      219 jump tables)
- [x] `setjmp` and `longjmp`, which the game uses for Lua errors
- [x] Game module: the program builds the game on the player's PC with the bundled compiler. The C++
      and Python versions of the recompiler write identical code (197 files)
- [x] USA, Europe and Japan discs, with the 50 Hz mode of the European disc

## Hardware and system

- [x] Start screens, movies, title screen and music
- [x] Video at 59.94 Hz with the 480p timing of the Wii
- [x] Graphics on a separate thread
- [x] Saves: save, overwrite and load. If Windows refuses to write a save, the game shows a message and
      keeps the old save
- [x] Speech, music and sound effects
- [x] Installation from a disc image, with a check of the game data at each start

## Game

- [x] New game, Create-a-Sim, first case and free play
- [x] Full playthrough to the ending and the credits, with no crash. A script (`tools/g3_play.py`) did
      the story. A person played the puzzles, bosses, minigames and travel by hand
- [x] Comparison with Dolphin: all 8 worlds, about 20 interiors, the train map, the Harrier flight, the
      credits and the four minigames

## Input

- [x] Keyboard, mouse and gamepads, with adjustable bindings
- [x] Wii Remote with Nunchuk: pairing, pointer, rumble and reconnection
- [x] DSU motion controllers and phones
- [x] Names from the keyboard in Create-a-Sim
- [x] Mouse camera

## Picture and speed

- [x] Internal resolution from 1x to 6x, with an automatic mode
- [x] MSAA, FXAA, anisotropic filtering, sharpening and HD texture packs
- [x] 60 fps and 120 fps at the correct game speed
- [x] Adjustable field of view
- [x] Ultrawide screens up to 32:9
- [x] 30 fps on a PC with 2 CPU cores

## Program

- [x] Launcher and F1 menu in seven languages
- [x] Update check with an optional download
- [x] Import and export of Dolphin saves
- [x] Bug reports and sound recordings for problem reports
- [x] Quick start, and an option to skip the launcher
- [x] Unlock options, and travel to the story places after the story
- [x] Release package without game code

## Not complete

- [ ] First public release
- [ ] Linux and Steam Deck: the code is ready, but nobody has built or tested it ([linux.md](linux.md))
- [ ] Android: the game module compiles for ARM64. The graphics and the app do not exist yet
