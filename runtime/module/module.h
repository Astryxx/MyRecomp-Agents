#pragma once
// The game module contains the recompiled game code. The program builds it on the player's PC from
// the player's main.dol, so a release contains no game code. The build occurs at the first start,
// and again when the program or main.dol changes. The module is module/<game id>.dll (.so on
// Linux and Android) in the data folder. See docs/release.md. Android has no compiler: the PC
// program builds the Android module (Module_SetBuildTarget) and the phone imports it.
//
// Call these functions after Region_Select, because the module applies to the selected disc.
#include "../cpu/ppc_context.h"

#include <atomic>
#include <filesystem>
#include <mutex>
#include <string>

struct ModuleProgress
{
    std::atomic<int> done{ 0 }, total{ 0 };   // compile steps
    std::atomic<bool> cancel{ false };
    std::mutex lock;
    std::string stage;   // what it is doing, for the progress line
    void SetStage(const std::string& s) { std::lock_guard g(lock); stage = s; }
    std::string Stage() { std::lock_guard g(lock); return stage; }
};

// The build target: the system that Module_UpToDate and Module_Build work for. "host" (the
// default) is the system that the program runs on. "android-arm64" makes the game code of the
// Android version on a PC: module/android-arm64/<id>.so and .key, and the file for the phone,
// MyRecompAgents-<id>-android-arm64.mrmodule in the data folder (Module_AndroidFilePath). Android
// cannot build: there, both names select the host. False for an unknown name.
// Module_Load always loads the host module.
bool Module_SetBuildTarget(const char* name);

// The .mrmodule file that a build for "android-arm64" writes. Format: one ASCII line
// "MRMODULE 2 <game ID> android-arm64 <key> <size of the .so> <SHA-1 of the .so>\n", then the .so.
// The key and the SHA-1 are 40 lowercase hex digits. Version 1 had no SHA-1; the phone refuses it.
std::filesystem::path Module_AndroidFilePath(const std::filesystem::path& root);

// True if module/<id>.dll exists and was built from this exe and this main.dol. Otherwise
// false with a short reason for the log ("not built yet", "built by another version").
// Android: module/<id>.so and the key that the PC computed for it. The PC and the phone compute
// the same key, also when one was built from a Windows checkout (CR LF) and the other from a
// Linux checkout (LF).
bool Module_UpToDate(const std::filesystem::path& root, const std::filesystem::path& dataDir, std::string& why);

// Recompiles and builds module/<id>.dll; false with a message for the player on failure.
// For "android-arm64", the bundled clang must have the LLVM major version that the key of the
// Android module names (module.cpp); otherwise false.
// Android: always false; the message (in the current language) tells how the PC makes the game code.
bool Module_Build(const std::filesystem::path& root, const std::filesystem::path& dataDir, ModuleProgress& progress,
                  std::string& error);

// Loads module/<id>.dll; its code, or null with error.
const PPCRegionCode* Module_Load(const std::filesystem::path& root, std::string& error);

// Android: installs the game code from a .mrmodule file (a path or a content:// URI from the file
// dialog) as module/<id>.so. The file must be for the installed game, its key must be the key of
// the installed main.dol and this program, and the .so must have the SHA-1 of the header. The old
// module stays until the new one is complete and on the disk. False with a message for the player
// (in the current language) on failure.
// Elsewhere: always false.
bool Module_Import(const std::filesystem::path& root, const std::filesystem::path& dataDir, const std::string& pathOrUri,
                   std::string& error);

// Android: installs the newest .mrmodule file in Host_DropFolder() that fits, if the installed
// game code does not fit. True when it installed one. message tells what it did, or why no file
// fits (empty when there is nothing to tell), in the current language. Elsewhere: always false.
bool Module_ImportFromDropFolder(const std::filesystem::path& root, const std::filesystem::path& dataDir,
                                 std::string& message);

// --dump-recomp DIR: writes the generated sources (tools/check_recompiler.py compares them
// with tools/recomp.py's)
bool Module_DumpSources(const std::filesystem::path& dataDir, const std::filesystem::path& outDir, std::string& error);
