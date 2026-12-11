#pragma once
#include <string>
#include <vector>

// Import and export of Dolphin saves (F1 > System > Save data). The game and Dolphin keep the
// saves in the same format: MSM_00.bin to MSM_02.bin and banner.bin in
// title/00010000/<title>/data. <title> is 52365145 (USA), 52355850 (Europe) or 5235584a (Japan).
//
// An import goes to <root>/save_import/ first. The next start applies it before the game opens its
// NAND, and copies the current saves to <root>/save_backups/<time>/. An export makes a backup of
// the Dolphin saves in the same way and then copies the saves to the Dolphin folder.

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
// Copies the saves to a Dolphin user folder, after a backup of the Dolphin saves.
bool SaveTransfer_Export(const std::string& dolphinUser, std::string& message);
// Our save data folder (may not exist before the first save).
std::string SaveTransfer_OurSaveDir();
