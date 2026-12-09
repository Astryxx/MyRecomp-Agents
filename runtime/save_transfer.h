#pragma once
#include <string>
#include <vector>

// Save import and export with Dolphin (F1 > System > Save data). The game's saves are plain
// files in <nand>/title/00010000/<title>/data (MSM_00..02.bin, banner.bin), exactly as Dolphin
// keeps them in <Dolphin user folder>/Wii/title/00010000/<title>/data. <title> is the installed
// release's: 52365145 (R6QE, USA), 52355850 (R5XP, Europe), 5235584a (R5XJ, Japan).
//
// An import is staged in <root>/save_import/ and applied at the next start, before the game
// opens its NAND; the current saves are first copied to <root>/save_backups/<time>/.
// An export copies our saves into Dolphin's folder after backing Dolphin's up the same way.

extern std::string g_nandDir;   // main.cpp: this run's NAND root
extern std::string g_appRoot;   // main.cpp: the folder next to the exe (save_import/, save_backups/)

struct DolphinUser
{
    std::string dir;     // the Dolphin user folder
    bool hasSave;        // it holds MySims Agents save files of the installed release
};

// Dolphin user folders on this PC (%APPDATA%\Dolphin Emulator, Documents\Dolphin Emulator).
std::vector<DolphinUser> SaveTransfer_FindDolphin();
// The save data folder inside a picked path: a Dolphin user folder, a Wii NAND root, or the
// data folder itself. Empty when it holds no save files.
std::string SaveTransfer_FindSaveDir(const std::string& path);
// Stages the saves found in `path` for the next start. False with a message when none.
bool SaveTransfer_StageImport(const std::string& path, std::string& message);
// Startup, before IOS_Init: applies a staged import (backup first). Logs what it did.
void SaveTransfer_ApplyPending();
// Copies our saves into a Dolphin user folder (Dolphin's own files backed up first).
bool SaveTransfer_Export(const std::string& dolphinUser, std::string& message);
// Our save data folder (may not exist before the first save).
std::string SaveTransfer_OurSaveDir();
