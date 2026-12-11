#include "log.h"
#include "kernel/host.h"

#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <SDL3/SDL.h>
#ifdef _WIN32
#include <share.h>
#endif
#ifdef __ANDROID__
#include "android/gpu_driver.h"
#include "bug_report.h"
#include "ui/i18n.h"
#include <android/log.h>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <unistd.h>
#endif

static std::mutex s_logMutex;
static FILE* s_logFile = nullptr;
static std::string s_logPath;      // where s_logFile is (Log_MoveTo)
static uint64_t s_logStart = 0;   // set by Log_Open: no SDL call before main (SDL3.dll is delay-loaded)
int g_logLevel = 1;
bool g_noMessageBox = false;

#ifdef __ANDROID__
// Log_MarkRunFailed's marker and the log's file descriptor: fixed values, because the crash handler
// cannot build a path or take the log's lock
static char s_failMarker[1024];
static std::atomic<int> s_logFd{ -1 };
static std::string s_pendingPath;     // MyRecompAgents.report-pending: a failed run has no saved report
static std::string s_failedLogPath;   // MyRecompAgents.failed.log: the log of that run
static std::atomic<bool> s_reportPending{ false };
static bool s_failedFoundAtStart = false;

// The marker goes next to the log of Log_Open (the drop folder), which every start uses. A marker
// from the last run means that run failed: its log, now <name>.previous.log, is copied to
// <name>.failed.log, which later starts do not rotate, and the marker becomes the pending state.
// The pending state stays until Log_FailedRunReported.
static void TakeFailMarker(const char* logPath)
{
    namespace fs = std::filesystem;
    const fs::path log(logPath);
    const fs::path marker = fs::path(log).replace_filename("MyRecompAgents.failed");
    const std::string m = marker.string();
    if (m.size() >= sizeof(s_failMarker)) return;
    memcpy(s_failMarker, m.c_str(), m.size() + 1);
    const fs::path pending = fs::path(log).replace_filename("MyRecompAgents.report-pending");
    fs::path failedLog = log, previous = log;
    failedLog.replace_extension(".failed" + log.extension().string());
    previous.replace_extension(".previous" + log.extension().string());
    s_pendingPath = pending.string();
    s_failedLogPath = failedLog.string();
    std::error_code ec;
    if (fs::exists(marker, ec))
    {
        s_failedFoundAtStart = true;
        {
            // the marker's lines after the first one: the fatal error or the signal
            std::ifstream f(marker);
            std::string line;
            for (int i = 0; std::getline(f, line) && i < 4; i++)
                if (i > 0 && !line.empty()) Log_Write(2, "the last run failed: " + line);
        }
        fs::remove(failedLog, ec);   // the log of an older failed run
        if (fs::exists(previous, ec) && !fs::copy_file(previous, failedLog, fs::copy_options::overwrite_existing, ec))
            Log_Write(2, "cannot keep the log of the failed run as " + failedLog.string() + " (" + ec.message() + ")");
        fs::rename(marker, pending, ec);   // replaces the pending state of an older run
        if (ec)
        {
            std::ofstream(pending) << "A failed run has no saved bug report.\n";
            fs::remove(marker, ec);
        }
    }
    s_reportPending = fs::exists(pending, ec);
}
#endif

bool Log_PreviousRunFailed()
{
#ifdef __ANDROID__
    return s_reportPending;
#else
    return false;
#endif
}

bool Log_FailedRunFoundAtStart()
{
#ifdef __ANDROID__
    return s_failedFoundAtStart;
#else
    return false;
#endif
}

void Log_FailedRunReported()
{
#ifdef __ANDROID__
    if (!s_reportPending.exchange(false)) return;
    std::error_code ec;
    std::filesystem::remove(s_pendingPath, ec);
    Log_Write(1, "bug report saved: the failed run is reported");
#endif
}

std::string Log_FailedLogPath()
{
#ifdef __ANDROID__
    std::error_code ec;
    if (!s_failedLogPath.empty() && std::filesystem::exists(s_failedLogPath, ec)) return s_failedLogPath;
#endif
    return {};
}

#ifdef __ANDROID__
// write() until all of text is written; async-signal-safe
static void WriteAll(int fd, const char* text, size_t n)
{
    while (n)
    {
        const ssize_t w = write(fd, text, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        text += w;
        n -= (size_t)w;
    }
}
#endif

void Log_MarkRunFailed(const char* detail)
{
#ifdef __ANDROID__
    // only async-signal-safe calls here
    if (!s_failMarker[0]) return;
    const int fd = open(s_failMarker, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    static const char kText[] = "The last run ended with a fatal error or a crash.\n";
    WriteAll(fd, kText, sizeof(kText) - 1);
    if (detail && *detail)
    {
        const size_t n = strlen(detail);
        WriteAll(fd, detail, n);
        if (detail[n - 1] != '\n') WriteAll(fd, "\n", 1);
    }
    close(fd);
#else
    (void)detail;
#endif
}

void Log_WriteSignalSafe(const char* text)
{
#ifdef __ANDROID__
    const int fd = s_logFd.load();
    if (fd < 0 || !text) return;
    // The lock keeps the lines of other threads out while it is held. A crash inside Log_Write
    // holds it on this thread: then this writes without it.
    const bool locked = s_logMutex.try_lock();
    WriteAll(fd, text, strlen(text));
    if (locked) s_logMutex.unlock();
#else
    (void)text;
#endif
}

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

// continueRun: the program restarted itself to apply a setting. Continue the current log, so that
// the log of the previous session is not lost.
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
#ifdef __ANDROID__
    if (s_logFile) s_logFd = fileno(s_logFile);
    if (s_logFile && !continueRun) TakeFailMarker(path);
#endif
    if (continueRun) Log_Write(1, "--- the game restarted ---");
}

void Log_Write(int level, const std::string& s)
{
    if (level < g_logLevel)
        return;
    static const char* kTag[] = { "D", "I", "W", "E" };
    std::lock_guard<std::mutex> lk(s_logMutex);
#ifdef __ANDROID__
    // an app has no terminal: logcat ("adb logcat -s MyRecompAgents") takes the place of stdout
    static const int kPrio[] = { ANDROID_LOG_DEBUG, ANDROID_LOG_INFO, ANDROID_LOG_WARN, ANDROID_LOG_ERROR };
    __android_log_write(kPrio[level & 3], "MyRecompAgents", s.c_str());
#else
    fprintf(stdout, "[%s] %s\n", kTag[level & 3], s.c_str());
#endif
    if (s_logFile)
    {
        // the file gets a timestamp (seconds since start) for timing analysis
        double t = (SDL_GetTicks() - s_logStart) / 1000.0;
        fprintf(s_logFile, "[%s %8.3f] %s\n", kTag[level & 3], t, s.c_str());
        fflush(s_logFile);
    }
}

static const char kFatalTitle[] = "MyRecomp - Agents - fatal error";

#ifdef __ANDROID__
// Set on the thread that runs Fatal and on the plain thread that shows its dialog
static thread_local bool t_inFatal = false;
static std::atomic<bool> s_fatalShown{ false };

static void FatalNote(const std::string& text) { Host_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kFatalTitle, text.c_str()); }

// A saved report holds the log of this run and the failed-run logs: the next start asks for none
static void FatalReported()
{
    Log_FailedRunReported();
    if (s_failMarker[0]) unlink(s_failMarker);
}

// The fatal error with "Save bug report" and "Close". The player cannot reach the log in the drop
// folder (file managers cannot open it on Android 13 and later), so "Save bug report" writes a report
// and lets the player choose where Android saves a copy. A cancelled or failed copy shows the error
// again. Runs on a plain thread (the message boxes and the save dialog reach Java). Each box waits
// for a message box that another thread has open (Host_ShowMessageBox). Host_SaveCopyAsWait always
// returns, so the dialog always reaches "Close".
static void FatalDialog(const std::string& s)
{
    t_inFatal = true;   // a fatal error in here ends the app at once
    // TR is safe on any thread (its own mutex); before config.ini is loaded it gives English
    const std::string text = s + "\n\n" + TR("Save a bug report to send the log.");
    std::filesystem::path report;
    for (;;)
    {
        const SDL_MessageBoxButtonData buttons[] = {
            { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, TR("Save bug report") },
            { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, TR("Close") },
        };
        const SDL_MessageBoxData data{ SDL_MESSAGEBOX_ERROR, nullptr, kFatalTitle, text.c_str(), 2, buttons, nullptr };
        if (Host_ShowMessageBox(data) != 1) return;
        std::string error;
        if (report.empty() && !BugReport_WriteNow(false, report, error))
        {
            FatalNote(TRF("The bug report could not be written: {0}", { error }));
            return;
        }
        const std::u8string name = report.filename().u8string();
        if (Host_SaveCopyAsWait(report, std::string(name.begin(), name.end()), error))
        {
            FatalReported();
            FatalNote(TRF("Saved \"{0}\". Send that file with a few words on what happened.", { Host_SaveCopyGet().name }));
            return;
        }
        if (!error.empty()) FatalNote(TRF("The bug report was not saved: {0}", { error }));
    }
}
#endif

void Fatal(const std::string& s)
{
#ifdef __ANDROID__
    if (t_inFatal)
    {
        Log_Write(3, "FATAL (while showing a fatal error): " + s);
        _Exit(1);
    }
    t_inFatal = true;
#endif
    Log_Write(3, "FATAL: " + s);
    fflush(stdout);
#ifdef __ANDROID__
    // The first fatal error shows its dialog and ends the app; a fatal error on another thread
    // meanwhile waits for that.
    if (s_fatalShown.exchange(true))
        for (;;) SDL_Delay(1000);
    // the first line of the error goes into the marker, and the next start logs it
    Log_MarkRunFailed(("Fatal error: " + s.substr(0, s.find('\n'))).c_str());
    // A fatal error is not a GPU driver crash: the next start must not switch the driver for it.
    // A failed D3D11 start already chose the next driver in Video_DeviceHelp.
    GpuDriver_MarkStarted();
    // the dialogs reach Java, which a game thread (a fiber) must not call
    if (!g_noMessageBox) Host_RunOnPlainThread([&] { FatalDialog(s); });
#else
    if (!g_noMessageBox) Host_RunOnPlainThread([&] { SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, kFatalTitle, s.c_str(), nullptr); });
#endif
    { void Input_StopRumble(); Input_StopRumble(); }
    _Exit(1);
}

#ifndef __ANDROID__
// Host_ShowMessageBox and Host_ShowSimpleMessageBox of the other systems (kernel/host.h). They are
// here because kernel/host.cpp is also part of bkr_install, which has no SDL.
int Host_ShowMessageBox(const SDL_MessageBoxData& data)
{
    int id = -1;
    return SDL_ShowMessageBox(&data, &id) ? id : -1;
}

bool Host_ShowSimpleMessageBox(uint32_t flags, const char* title, const char* message)
{
    return SDL_ShowSimpleMessageBox((SDL_MessageBoxFlags)flags, title, message, nullptr);
}
#endif

std::string Log_FilePath()
{
    std::lock_guard<std::mutex> lk(s_logMutex);
    return s_logFile ? s_logPath : std::string();
}

// The data folder changed (the selection at the first start, kernel/paths.cpp). Move the log of
// this session to newPath and continue there.
void Log_MoveTo(const char* newPath)
{
    namespace fs = std::filesystem;
    std::lock_guard<std::mutex> lk(s_logMutex);
    if (s_logPath == newPath) return;
    if (s_logFile)
    {
#ifdef __ANDROID__
        s_logFd = -1;
#endif
        fclose(s_logFile);
        s_logFile = nullptr;
    }
    if (!s_logPath.empty())
    {
        // a rename to a different drive is not possible: copy the file, then delete it
        std::error_code ec;
        fs::rename(s_logPath, newPath, ec);
        if (ec && fs::copy_file(s_logPath, newPath, fs::copy_options::overwrite_existing, ec)) fs::remove(s_logPath, ec);
    }
#ifdef _WIN32
    s_logFile = _fsopen(newPath, "a", _SH_DENYWR);
#else
    s_logFile = fopen(newPath, "a");
#endif
#ifdef __ANDROID__
    if (s_logFile) s_logFd = fileno(s_logFile);
#endif
    s_logPath = newPath;
}
