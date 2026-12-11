#pragma once
// Small host OS services shared by the runtime (Win32 on Windows, POSIX elsewhere).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>

struct SDL_MessageBoxData;

// Auto-reset event: Set wakes one waiter (or the next Wait).
class HostEvent
{
public:
    HostEvent();
    ~HostEvent();
    HostEvent(const HostEvent&) = delete;
    HostEvent& operator=(const HostEvent&) = delete;
    void Set();
    // Waits up to ms milliseconds; true if the event was set.
    bool Wait(uint32_t ms);
    // Waits up to ns nanoseconds with sub-millisecond precision (Windows: a high-resolution
    // waitable timer, since plain waits follow the ~15.6 ms system tick for throttled processes).
    bool WaitPrecise(uint64_t ns);

private:
    struct Impl;
    Impl* m;
};

enum class HostPriority { BelowNormal, Normal, AboveNormal, Highest, TimeCritical };
void Host_SetThreadName(const char* name);
void Host_SetThreadPriority(HostPriority p);
// Monotonic high-resolution counter and its frequency (ticks per second)
uint64_t Host_Counter();
uint64_t Host_CounterFreq();
void Host_SleepMs(uint32_t ms);
// Raises the system timer resolution where that matters (Windows' timeBeginPeriod(1)).
void Host_PreciseTimers();

// Files by path (UTF-8 safe on Windows); 64-bit seek
FILE* Host_Open(const std::filesystem::path& p, const char* mode);
int Host_Seek64(FILE* f, int64_t offset, int whence);
// The running executable. Android: <data folder>/app/MyRecompAgents, which does not exist. The
// files that ship in the APK are copied next to it (kernel/android_app.cpp), so code that looks
// next to the exe finds them.
std::filesystem::path Host_ExePath();
// Case-insensitive ASCII compare (like strcmp)
int Host_StrICmp(const char* a, const char* b);
// Remembers the command line (Host_Restart starts the game again with it)
void Host_SetArgs(int argc, char** argv);
// Starts a new instance with the remembered command line plus extraArg; true if it started.
// Android: always false (see Host_CanRestart).
bool Host_Restart(const char* extraArg);
// False on Android: an app cannot start its own process again. True elsewhere.
bool Host_CanRestart();

// Android: runs fn on an ordinary thread and waits for it. Use it for SDL calls that reach Java
// (JNI) from game threads, which run on fibers with stacks that Java does not know: message
// boxes, rumble, file dialogs started from game code. Elsewhere: calls fn.
void Host_RunOnPlainThread(const std::function<void()>& fn);

// Shows a message box and returns the id of the pressed button, or -1 on error. Android: SDL's Java
// code keeps one answer for all message boxes, so this shows one box at a time: a call waits while
// another thread's box is open. The box runs on a plain thread (Host_RunOnPlainThread), so game
// threads can call this. A call from inside a box call (the thread that waits for a box, or the
// thread that shows it) gets -1 at once instead of waiting for itself. Elsewhere:
// SDL_ShowMessageBox. Defined in kernel/host.cpp on Android and in log.cpp elsewhere (bkr_install,
// which also has host.cpp, has no SDL).
int Host_ShowMessageBox(const SDL_MessageBoxData& data);
// The same for a box with one "OK" button. flags: SDL_MESSAGEBOX_ERROR, _WARNING or _INFORMATION.
// True when the box was shown.
bool Host_ShowSimpleMessageBox(uint32_t flags, const char* title, const char* message);

// Android: the app's folder on the shared storage
// (/storage/emulated/0/Android/data/<package>/files). USB and "adb push" reach it. The logs, bug
// reports, sound captures and screenshots go there, and the program finds disc images, game code
// files (.mrmodule) and texture packs (textures/) there. Elsewhere: an empty path.
// File managers cannot open this folder on Android 13 and later: Host_SaveCopyAs takes files out.
std::filesystem::path Host_DropFolder();

// "Save a copy": a copy of a file in a place that the player chooses (Android's save dialog).
enum class SaveCopyState { Idle, Waiting, Copying, Done, Failed, Cancelled };
struct SaveCopyInfo
{
    SaveCopyState state = SaveCopyState::Idle;
    std::string name;    // the file name that the player chose (from Copying on)
    std::string error;   // why the copy failed (Failed), in English
};
// Android: shows Android's save dialog for a copy of file (suggestedName is the default file name),
// then copies the file there on a worker thread. Returns at once. Does nothing while one runs.
// Other systems: not available (state stays Idle).
void Host_SaveCopyAs(const std::filesystem::path& file, const std::string& suggestedName);
SaveCopyInfo Host_SaveCopyGet();
// The same, but waits until the copy ends; only on a plain thread (not a game fiber). Returns true
// when saved. error stays empty when the player cancels the dialog.
// Android can drop the dialog's answer (for example when it recreates the activity). When the app has
// been in front for 5 s after the dialog closed, or the dialog has not opened within 30 s, without an
// answer, the copy counts as cancelled (state Cancelled), so Host_SaveCopyAs and this function never
// wait forever. A late answer is then ignored. SDL keeps the dropped dialog open on its side, so the
// next dialog may fail with SDL's error (state Failed).
bool Host_SaveCopyAsWait(const std::filesystem::path& file, const std::string& suggestedName, std::string& error);
