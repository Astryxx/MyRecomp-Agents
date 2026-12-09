#include "log.h"

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <SDL3/SDL.h>
#ifdef _WIN32
#include <share.h>
#endif

static std::mutex s_logMutex;
static FILE* s_logFile = nullptr;
static std::string s_logPath;      // where s_logFile is (Log_MoveTo)
static uint64_t s_logStart = 0;   // set by Log_Open: no SDL call before main (SDL3.dll is delay-loaded)
int g_logLevel = 1;
bool g_noMessageBox = false;

// Keeps the last run's log as <name>.previous.log, so a crash log survives the next start.
// Returns false while the old file is still open (a restart: the old process is exiting).
static bool KeepPreviousLog(const std::filesystem::path& log)
{
    std::filesystem::path prev = log;
    prev.replace_extension(".previous" + log.extension().string());
    std::error_code ec;
    if (!std::filesystem::exists(log, ec))
        return true;
    std::filesystem::rename(log, prev, ec);   // replaces an older .previous.log
    return !ec;
}

// continueRun: the game restarted itself (a setting that needs a restart): add to this run's
// log instead of starting a new one, so the restart doesn't push out the previous run's log.
void Log_Open(const char* path, bool continueRun)
{
    s_logStart = SDL_GetTicks();
    s_logPath = path;
    const char* mode = continueRun ? "a" : "w";
    // The old process may still hold the log for a moment (after a restart it exits right
    // after starting this one): wait up to 2 s for it, then write over it.
    for (int i = 0; i < 40 && !continueRun && !KeepPreviousLog(path); i++)
        SDL_Delay(50);
#ifdef _WIN32
    // shared so the log can be read while the game is running
    for (int i = 0; i < 40 && !s_logFile; i++)
    {
        s_logFile = _fsopen(path, mode, _SH_DENYWR);
        if (!s_logFile) SDL_Delay(50);
    }
#else
    s_logFile = fopen(path, mode);
#endif
    if (continueRun) Log_Write(1, "--- the game restarted ---");
}

void Log_Write(int level, const std::string& s)
{
    if (level < g_logLevel)
        return;
    static const char* kTag[] = { "D", "I", "W", "E" };
    std::lock_guard<std::mutex> lk(s_logMutex);
    fprintf(stdout, "[%s] %s\n", kTag[level & 3], s.c_str());
    if (s_logFile)
    {
        // the file gets a timestamp (seconds since start) for timing analysis
        double t = (SDL_GetTicks() - s_logStart) / 1000.0;
        fprintf(s_logFile, "[%s %8.3f] %s\n", kTag[level & 3], t, s.c_str());
        fflush(s_logFile);
    }
}

void Fatal(const std::string& s)
{
    Log_Write(3, "FATAL: " + s);
    fflush(stdout);
    if (!g_noMessageBox) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MyRecomp - Agents - fatal error", s.c_str(), nullptr);
    { void Input_StopRumble(); Input_StopRumble(); }
    _Exit(1);
}

// The data folder changed (the launcher's first-run choice, kernel/paths.cpp): this run's log
// continues at newPath, with what was written so far.
void Log_MoveTo(const char* newPath)
{
    namespace fs = std::filesystem;
    std::lock_guard<std::mutex> lk(s_logMutex);
    if (s_logPath == newPath) return;
    if (s_logFile)
    {
        fclose(s_logFile);
        s_logFile = nullptr;
    }
    if (!s_logPath.empty())
    {
        // another drive can't take a rename: copy, then delete
        std::error_code ec;
        fs::rename(s_logPath, newPath, ec);
        if (ec && fs::copy_file(s_logPath, newPath, fs::copy_options::overwrite_existing, ec)) fs::remove(s_logPath, ec);
    }
#ifdef _WIN32
    s_logFile = _fsopen(newPath, "a", _SH_DENYWR);
#else
    s_logFile = fopen(newPath, "a");
#endif
    s_logPath = newPath;
}
