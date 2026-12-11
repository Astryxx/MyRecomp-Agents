// The data folder (paths.h). The program selects it one time at the start, in this sequence:
//  1. portable.txt is next to the exe: portable.
//  2. The folder in %LOCALAPPDATA% contains settings, saves or game data: AppData.
//  3. Settings, saves or game data are next to the exe: portable. This applies to the
//     development folder and to old installations. The program writes portable.txt, and it does
//     not move files, because the disc data is 2.2 GB.
//  4. There is no data: AppData.
// The launcher offers "Portable install" while the data folder has no saves, no game module and no
// disc data. The settings and the log move to the selected folder.
//
// The program uses %LOCALAPPDATA% and not the roaming %APPDATA%, because the data is large and
// applies to one PC.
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
#ifdef __ANDROID__
#include <SDL3/SDL_system.h>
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
    "This file makes MyRecomp - Agents a portable installation. The settings, the saves and the game\r\n"
    "data stay in this folder, so you can move or copy the folder, for example to a USB drive.\r\n"
    "\r\n"
#ifdef _WIN32
    "If you delete this file, the game uses %LOCALAPPDATA%\\MyRecompAgents. To change to that folder,\r\n"
#else
    "If you delete this file, the game uses $XDG_DATA_HOME/MyRecompAgents, or\r\n"
    "~/.local/share/MyRecompAgents if XDG_DATA_HOME is not set. To change to that folder,\r\n"
#endif
    "close the game, move config.ini and the folders nand, save_backups, game and module there, and\r\n"
    "then delete this file.\r\n";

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
    std::error_code ec;
#ifdef __ANDROID__
    // The app's internal storage: only this app reads it, and Android loads code (the game
    // module) only from there. The first calls ask Java for the folders; later calls use stored
    // values, so game threads never need Java for them.
    const char* internal = SDL_GetAndroidInternalStoragePath();
    if (!internal) Fatal(std::string("The app cannot find its storage folder: ") + SDL_GetError());
    s_data = s_appData = internal;
    s_exe = Host_ExePath().parent_path();
    (void)Host_DropFolder();
    s_portable = false;
    s_why = "the app's internal storage";
    s_firstRun = !HasSavesOrGame(s_data);
    fs::create_directories(s_exe, ec);
#else
    s_exe = Host_ExePath().parent_path();
    s_appData = AppDataFolder();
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
#endif
}

const fs::path& Paths_Exe() { return s_exe; }
const fs::path& Paths_Data() { return s_data; }
bool Paths_Portable() { return s_portable; }
bool Paths_FirstRun() { return s_firstRun; }
const char* Paths_Why() { return s_why; }

bool Paths_SetPortable(bool portable, std::string& err)
{
    if (portable == s_portable) return true;
#ifdef __ANDROID__
    err = "A portable install is not available on Android.";
    return false;
#endif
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
    // Only the files of this session: the settings and the log. At the first start there is no
    // other data, and the program folder contains the program.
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
    else fs::remove(from, ec);   // the AppData folder of the program, if it is empty
    LOG_INFO("data folder: {} ({})", to.string(), portable ? "portable install, chosen in the launcher" : "AppData, chosen in the launcher");
    return true;
}
