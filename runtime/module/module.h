#pragma once
// The game module contains the recompiled game code. The program builds it on the player's PC from
// the player's main.dol, so a release contains no game code. The build occurs at the first start,
// and again when the program or main.dol changes. The module is module/<game id>.dll (.so on
// Linux) in the data folder. See docs/release.md.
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
