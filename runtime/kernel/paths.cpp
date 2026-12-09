// The data folder: AppData by default, the program's folder for a portable install (paths.h).
//
// Chosen once at start, in this order:
//   1. portable.txt next to the exe: portable.
//   2. Our folder in %LOCALAPPDATA% holds settings, saves or game data: AppData.
//   3. Settings, saves or game data next to the exe (every install before this change, and the
//      development folder): portable, and portable.txt is written so it stays that way. Nothing
//      is moved (the disc data alone is 2.2 GB).
//   4. Nothing anywhere: AppData.
// The launcher offers "Portable install" while the data folder holds no saves, no built game and
// no installed disc data (only settings and the log, which move with the choice).
// %LOCALAPPDATA% rather than the roaming %APPDATA%: the disc data and the built game are large
// and belong to this PC.
#include "paths.h"
#include "host.h"
#include "../config.h"
#include "../log.h"

#include <cstdlib>
#include <fstream>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "ole32.lib")
#endif

namespace fs = std::filesystem;

namespace
{
fs::path s_exe, s_data, s_appData;
bool s_portable = false, s_firstRun = false;
const char* s_why = "";

constexpr const char* kMarker = "portable.txt";
constexpr const char* kLog = "MyRecompAgents.log";
constexpr const char* kMarkerText =
    "This file makes MyRecomp - Agents a portable install: its settings, saves and game data stay in\r\n"
    "this folder, so the whole folder can be moved or copied (to a USB stick, say).\r\n"
    "\r\n"
    "Without this file the game keeps them in %LOCALAPPDATA%\\MyRecompAgents. To switch, close the\r\n"
    "game, move config.ini and the nand, save_backups, game and module folders there, then delete\r\n"
    "this file.\r\n";

fs::path AppDataFolder()
{
    // test aid: BKR_DATA_HOME=<folder> stands in for %LOCALAPPDATA% (fresh-install tests)
    if (const char* t = std::getenv("BKR_DATA_HOME"); t && *t) return fs::path(t) / "MyRecompAgents";
#ifdef _WIN32
    PWSTR p = nullptr;
    fs::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p)) && p) out = fs::path(p) / "MyRecompAgents";
    CoTaskMemFree(p);
    return out;
#else
    if (const char* x = std::getenv("XDG_DATA_HOME"); x && *x) return fs::path(x) / "MyRecompAgents";
    if (const char* h = std::getenv("HOME"); h && *h) return fs::path(h) / ".local" / "share" / "MyRecompAgents";
    return {};
#endif
}

// saves, the built game or installed disc data in dir
bool HasSavesOrGame(const fs::path& dir)
{
    std::error_code ec;
    return fs::exists(dir / "nand", ec) || fs::exists(dir / "module", ec) || fs::exists(dir / "game" / "extracted", ec);
}

// ... or settings
bool HasGameData(const fs::path& dir)
{
    std::error_code ec;
    return HasSavesOrGame(dir) || fs::exists(dir / "config.ini", ec);
}

bool WriteMarker(const fs::path& dir)
{
    std::ofstream f(dir / kMarker, std::ios::binary | std::ios::trunc);
    f << kMarkerText;
    return (bool)f.flush();
}

// a file to another folder (rename, or copy and delete across drives)
bool MoveOne(const fs::path& from, const fs::path& to)
{
    std::error_code ec;
    if (!fs::exists(from, ec)) return true;
    fs::rename(from, to, ec);
    if (!ec) return true;
    if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) return false;
    fs::remove(from, ec);
    return true;
}
}   // namespace

void Paths_Init()
{
    s_exe = Host_ExePath().parent_path();
    s_appData = AppDataFolder();
    std::error_code ec;
    if (fs::exists(s_exe / kMarker, ec)) { s_portable = true; s_why = "portable.txt"; }
    else if (!s_appData.empty() && HasGameData(s_appData)) { s_portable = false; s_why = "settings found there"; }
    else if (HasGameData(s_exe))
    {
        s_portable = true;
        s_why = "an install from before AppData was the default; kept in place";
        WriteMarker(s_exe);
    }
    else if (s_appData.empty()) { s_portable = true; s_why = "no AppData folder on this system"; }
    else { s_portable = false; s_why = "first start"; }
    s_data = s_portable ? s_exe : s_appData;
    // until something big is there, the choice can still be made (and changed) in the launcher
    s_firstRun = !HasSavesOrGame(s_data);
    fs::create_directories(s_data, ec);
}

const fs::path& Paths_Exe() { return s_exe; }
const fs::path& Paths_Data() { return s_data; }
bool Paths_Portable() { return s_portable; }
bool Paths_FirstRun() { return s_firstRun; }
const char* Paths_Why() { return s_why; }

bool Paths_SetPortable(bool portable, std::string& err)
{
    if (portable == s_portable) return true;
    std::error_code ec;
    const fs::path from = s_data, to = portable ? s_exe : s_appData;
    if (portable)
    {
        if (!WriteMarker(s_exe))
        {
            err = "The game's folder can't be written (" + s_exe.string() + "). For a portable install, move the "
                  "folder somewhere you own, such as Documents.";
            return false;
        }
    }
    else
    {
        fs::create_directories(to, ec);
        if (ec)
        {
            err = "Could not create " + to.string() + " (" + ec.message() + ").";
            return false;
        }
    }
    // only what this run has written so far: the settings and the log (at first run nothing else
    // exists yet, and the program's folder holds the program itself)
    if (!MoveOne(from / "config.ini", to / "config.ini"))
    {
        if (portable) fs::remove(s_exe / kMarker, ec);
        err = "Could not move the settings to " + to.string() + ".";
        return false;
    }
    s_data = to;
    s_portable = portable;
    Config_Load((to / "config.ini").string());
    Log_MoveTo((to / kLog).string().c_str());
    if (!portable) fs::remove(s_exe / kMarker, ec);
    else fs::remove(from, ec);   // our AppData folder, if nothing else is in it
    LOG_INFO("data folder: {} ({})", to.string(), portable ? "portable install, chosen in the launcher" : "AppData, chosen in the launcher");
    return true;
}
