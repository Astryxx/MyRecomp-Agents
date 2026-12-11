#pragma once
#include <filesystem>
#include <string>

// The folders of the program (kernel/paths.cpp):
// - Paths_Exe(): the program folder, with the exe, SDL3.dll, llvm/ and the supplied shader cache.
//   Only the updater writes to it.
// - Paths_Data(): the data folder, with config.ini, saves (nand/, save_backups/), disc data
//   (game/), the game module (module/), shaders (shadercache/), logs, screenshots, bug reports,
//   texture packs and texture dumps. The default is %LOCALAPPDATA%\MyRecompAgents. A portable
//   installation (portable.txt next to the exe) uses the program folder.
// Android: the data folder is the app's internal storage (/data/user/0/<package>/files), never
// portable. The program folder is <data folder>/app, with the files that ship in the APK
// (kernel/android_app.cpp copies them). The logs, bug reports, sound captures, screenshots and
// texture packs are in the drop folder (Host_DropFolder), where the player can reach them.
void Paths_Init();   // selects the data folder; call it first in main()
const std::filesystem::path& Paths_Exe();
const std::filesystem::path& Paths_Data();
bool Paths_Portable();
// No saves, built game or installed disc data in the data folder when the game started: the
// launcher offers the portable choice.
bool Paths_FirstRun();
// Why this folder was chosen, for the log.
const char* Paths_Why();
// The selection at the first start: moves the settings and the log of this session to the other
// folder, and writes or removes portable.txt. Returns false and sets err if the program cannot
// write to its folder.
bool Paths_SetPortable(bool portable, std::string& err);
