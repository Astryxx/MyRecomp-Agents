#pragma once
// The game module: the recompiled game code, built on the player's PC from their own
// main.dol. No game code ships with the release: on first start (and whenever the exe or
// the installed main.dol changes) the exe recompiles main.dol to C++ (recompiler.cpp),
// compiles it with the bundled clang into module/<game id>.dll next to the exe, and loads
// that DLL (docs/release.md).
//
// Call after Region_Select (the module is for the selected release).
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

// True if module/<id>.dll exists and was built from this exe and this main.dol. Otherwise
// false with a short reason for the log ("not built yet", "built by another version").
bool Module_UpToDate(const std::filesystem::path& root, const std::filesystem::path& dataDir, std::string& why);

// Recompiles and builds module/<id>.dll; false with a message for the player on failure.
bool Module_Build(const std::filesystem::path& root, const std::filesystem::path& dataDir, ModuleProgress& progress,
                  std::string& error);

// Loads module/<id>.dll; its code, or null with error.
const PPCRegionCode* Module_Load(const std::filesystem::path& root, std::string& error);

// --dump-recomp DIR: writes the generated sources (tools/check_recompiler.py compares them
// with tools/recomp.py's)
bool Module_DumpSources(const std::filesystem::path& dataDir, const std::filesystem::path& outDir, std::string& error);
