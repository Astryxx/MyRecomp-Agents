#pragma once
#include <filesystem>
#include <string>

// Where the game keeps what it writes (kernel/paths.cpp):
// - Paths_Exe(): the program's own folder: the exe, SDL3.dll, llvm/, the shader cache that ships
//   with it. Only the updater writes there.
// - Paths_Data(): settings (config.ini), saves (nand/, save_backups/), the installed disc data
//   (game/), the game built for this PC (module/), shaders compiled here (shadercache/), logs,
//   screenshots, bug reports, texture packs and dumps. By default %LOCALAPPDATA%\MyRecompAgents;
//   a portable install (portable.txt next to the exe) keeps it all in the program's folder.
void Paths_Init();   // first thing in main(): decides where the data folder is
const std::filesystem::path& Paths_Exe();
const std::filesystem::path& Paths_Data();
bool Paths_Portable();
// No saves, built game or installed disc data in the data folder when the game started: the
// launcher offers the portable choice.
bool Paths_FirstRun();
// Why this folder was chosen, for the log.
const char* Paths_Why();
// The first-run choice: moves this run's settings and log to the other place, and writes or
// removes portable.txt. False with err when the program's folder can't be written.
bool Paths_SetPortable(bool portable, std::string& err);
