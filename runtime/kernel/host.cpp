#include "host.h"

#include <algorithm>

#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#include <cwchar>
#include <string>

struct HostEvent::Impl
{
    HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
};

HostEvent::HostEvent() : m(new Impl) {}
HostEvent::~HostEvent()
{
    CloseHandle(m->ev);
    if (m->timer) CloseHandle(m->timer);
    delete m;
}
void HostEvent::Set() { SetEvent(m->ev); }
bool HostEvent::Wait(uint32_t ms) { return WaitForSingleObject(m->ev, ms) == WAIT_OBJECT_0; }

bool HostEvent::WaitPrecise(uint64_t ns)
{
    if (!m->timer) return Wait((uint32_t)std::max<uint64_t>(1, ns / 1000000));
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)std::max<uint64_t>(1, ns / 100);   // relative, 100 ns units
    SetWaitableTimerEx(m->timer, &due, 0, nullptr, nullptr, nullptr, 0);
    HANDLE hs[2] = { m->ev, m->timer };
    DWORD r = WaitForMultipleObjects(2, hs, FALSE, INFINITE);
    CancelWaitableTimer(m->timer);
    return r == WAIT_OBJECT_0;
}

void Host_SetThreadName(const char* name)
{
    wchar_t w[64];
    MultiByteToWideChar(CP_UTF8, 0, name, -1, w, 64);
    SetThreadDescription(GetCurrentThread(), w);
}

void Host_SetThreadPriority(HostPriority p)
{
    int v = p == HostPriority::TimeCritical ? THREAD_PRIORITY_TIME_CRITICAL
          : p == HostPriority::BelowNormal  ? THREAD_PRIORITY_BELOW_NORMAL
          : p == HostPriority::AboveNormal  ? THREAD_PRIORITY_ABOVE_NORMAL
          : p == HostPriority::Highest      ? THREAD_PRIORITY_HIGHEST
                                            : THREAD_PRIORITY_NORMAL;
    SetThreadPriority(GetCurrentThread(), v);
}

uint64_t Host_Counter()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (uint64_t)c.QuadPart;
}

uint64_t Host_CounterFreq()
{
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return (uint64_t)f.QuadPart;
}

void Host_SleepMs(uint32_t ms) { Sleep(ms); }
void Host_PreciseTimers() { timeBeginPeriod(1); }

FILE* Host_Open(const std::filesystem::path& p, const char* mode)
{
    wchar_t wm[8] = {};
    for (int i = 0; i < 7 && mode[i]; i++) wm[i] = (wchar_t)mode[i];
    return _wfopen(p.c_str(), wm);
}

int Host_Seek64(FILE* f, int64_t offset, int whence) { return _fseeki64(f, offset, whence); }

std::filesystem::path Host_ExePath()
{
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return buf;
}

int Host_StrICmp(const char* a, const char* b) { return _stricmp(a, b); }

void Host_SetArgs(int, char**) {}   // Windows keeps the command line itself

bool Host_Restart(const char* extraArg)
{
    std::wstring cmd = GetCommandLineW();
    if (extraArg && !wcsstr(cmd.c_str(), std::filesystem::path(extraArg).c_str()))
        cmd += L" " + std::filesystem::path(extraArg).wstring();
    std::wstring exe = Host_ExePath().wstring();
    STARTUPINFOW si{ sizeof(si) };
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool Host_CanRestart() { return true; }
void Host_RunOnPlainThread(const std::function<void()>& fn) { fn(); }
std::filesystem::path Host_DropFolder() { return {}; }

void Host_SaveCopyAs(const std::filesystem::path&, const std::string&) {}
SaveCopyInfo Host_SaveCopyGet() { return {}; }
bool Host_SaveCopyAsWait(const std::filesystem::path&, const std::string&, std::string& error)
{
    error = "Saving a copy is only available on Android.";
    return false;
}

#else
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <pthread.h>
#include <sched.h>
#include <spawn.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <strings.h>
#include <string>
#include <vector>
#ifdef __ANDROID__
#include <atomic>
#include <cerrno>
#include <cstring>
#include <system_error>
#include <thread>
#include <jni.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_messagebox.h>
#include <SDL3/SDL_system.h>
#include "../log.h"
#endif

extern char** environ;

struct HostEvent::Impl
{
    std::mutex mu;
    std::condition_variable cv;
    bool set = false;
};

HostEvent::HostEvent() : m(new Impl) {}
HostEvent::~HostEvent() { delete m; }

void HostEvent::Set()
{
    {
        std::lock_guard lk(m->mu);
        m->set = true;
    }
    m->cv.notify_one();
}

bool HostEvent::Wait(uint32_t ms) { return WaitPrecise((uint64_t)ms * 1000000); }

bool HostEvent::WaitPrecise(uint64_t ns)
{
    std::unique_lock lk(m->mu);
    bool got = m->cv.wait_for(lk, std::chrono::nanoseconds(ns), [&] { return m->set; });
    m->set = false;
    return got;
}

void Host_SetThreadName(const char* name)
{
    char n[16];   // Linux limit, with the terminator
    snprintf(n, sizeof(n), "%s", name);
    pthread_setname_np(pthread_self(), n);
}

void Host_SetThreadPriority(HostPriority p)
{
#ifdef __ANDROID__
    // Android sets RLIMIT_NICE so that an app can give its own threads a negative nice value
    // (a higher priority) without a permission; apps use -16 and -19 for audio. The values follow
    // Android's THREAD_PRIORITY_DISPLAY (-4) and THREAD_PRIORITY_URGENT_DISPLAY (-8). A failure
    // keeps the thread as it is. The first try of each raised level writes one log line.
    const int nice = p == HostPriority::TimeCritical ? -10
                   : p == HostPriority::Highest      ? -8
                   : p == HostPriority::AboveNormal  ? -4
                   : p == HostPriority::BelowNormal  ? 5
                                                     : 0;
    const int r = setpriority(PRIO_PROCESS, (id_t)gettid(), nice);
    const int err = errno;
    static std::atomic<unsigned> s_logged{ 0 };
    const unsigned bit = 1u << (unsigned)p;
    if (nice < 0 && !(s_logged.fetch_or(bit) & bit))
    {
        if (r == 0) LOG_INFO("thread priority: nice {} set", nice);
        else LOG_WARN("thread priority: nice {} not allowed ({}); the thread keeps its priority", nice, strerror(err));
    }
#else
    // without privileges only a lower priority can be set; that is enough for below-normal
    if (p == HostPriority::BelowNormal) setpriority(PRIO_PROCESS, 0, 5);
#endif
}

uint64_t Host_Counter()
{
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}

uint64_t Host_CounterFreq() { return 1000000000ull; }
void Host_SleepMs(uint32_t ms) { usleep(ms * 1000); }
void Host_PreciseTimers() {}
FILE* Host_Open(const std::filesystem::path& p, const char* mode) { return fopen(p.c_str(), mode); }
int Host_Seek64(FILE* f, int64_t offset, int whence) { return fseeko(f, (off_t)offset, whence); }

std::filesystem::path Host_ExePath()
{
#ifdef __ANDROID__
    // /proc/self/exe is Android's app_process. The first call (main thread, at the start) asks
    // Java for the folder; later calls use the stored value.
    static const std::filesystem::path s_exe = [] {
        const char* data = SDL_GetAndroidInternalStoragePath();
        return data ? std::filesystem::path(data) / "app" / "MyRecompAgents" : std::filesystem::path();
    }();
    return s_exe;
#else
    std::error_code ec;
    return std::filesystem::read_symlink("/proc/self/exe", ec);
#endif
}

int Host_StrICmp(const char* a, const char* b) { return strcasecmp(a, b); }

static std::vector<std::string> s_args;
void Host_SetArgs(int argc, char** argv) { s_args.assign(argv, argv + argc); }

#ifdef __ANDROID__
bool Host_CanRestart() { return false; }

std::filesystem::path Host_DropFolder()
{
    // SDL creates the folder if it is not there. The first call is at the start (kernel/paths.cpp).
    static const std::filesystem::path s_drop = [] {
        const char* p = SDL_GetAndroidExternalStoragePath();
        return p ? std::filesystem::path(p) : std::filesystem::path();
    }();
    return s_drop;
}

// One ordinary thread runs the calls. SDL attaches it to Java at its first JNI call and it stays
// attached, so a call costs no new thread. While it is busy (an open message box), a call gets a
// thread of its own, so one caller never waits for another.
namespace
{
std::mutex s_plainCallMu;   // held by the caller whose job the worker runs
std::mutex s_plainMu;
std::condition_variable s_plainCv;
const std::function<void()>* s_plainJob = nullptr;
bool s_plainDone = false;
thread_local bool t_onPlainWorker = false;

void PlainWorker()
{
    t_onPlainWorker = true;
    Host_SetThreadName("plain-calls");
    std::unique_lock lk(s_plainMu);
    for (;;)
    {
        s_plainCv.wait(lk, [] { return s_plainJob != nullptr; });
        const std::function<void()>* job = s_plainJob;
        lk.unlock();
        (*job)();
        lk.lock();
        s_plainJob = nullptr;
        s_plainDone = true;
        s_plainCv.notify_all();
    }
}
}   // namespace

void Host_RunOnPlainThread(const std::function<void()>& fn)
{
    if (t_onPlainWorker)
    {
        fn();   // a call from a job on the worker (e.g. FATAL in a message box call)
        return;
    }
    std::unique_lock call(s_plainCallMu, std::try_to_lock);
    if (!call.owns_lock())
    {
        std::thread t([&fn] { fn(); });
        t.join();
        return;
    }
    static std::once_flag s_started;
    std::call_once(s_started, [] { std::thread(PlainWorker).detach(); });
    std::unique_lock lk(s_plainMu);
    s_plainDone = false;
    s_plainJob = &fn;
    s_plainCv.notify_all();
    s_plainCv.wait(lk, [] { return s_plainDone; });
}

// SDLActivity.messageboxShowMessageBox keeps the answer in one shared slot and wakes the waiter
// with notify(): two boxes at once would mix up their answers. One mutex lets one box open at a
// time. The waiting thread and the thread that shows the box are marked, so a box call from inside
// a box call returns -1 instead of waiting for itself.
namespace
{
std::mutex s_boxMu;
thread_local bool t_inBoxCall = false;
}   // namespace

int Host_ShowMessageBox(const SDL_MessageBoxData& data)
{
    if (t_inBoxCall)
    {
        LOG_WARN("message box \"{}\" not shown: it opened inside another message box call", data.title ? data.title : "");
        return -1;
    }
    std::lock_guard box(s_boxMu);   // waits while another thread's box is open
    t_inBoxCall = true;
    int id = -1;
    Host_RunOnPlainThread([&] {
        const bool was = t_inBoxCall;   // true when the plain thread is this thread
        t_inBoxCall = true;
        if (!SDL_ShowMessageBox(&data, &id)) id = -1;
        t_inBoxCall = was;
    });
    t_inBoxCall = false;
    return id;
}

bool Host_ShowSimpleMessageBox(uint32_t flags, const char* title, const char* message)
{
    const SDL_MessageBoxButtonData ok{ SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "OK" };
    const SDL_MessageBoxData data{ (SDL_MessageBoxFlags)flags, nullptr, title, message, 1, &ok, nullptr };
    return Host_ShowMessageBox(data) != -1;
}

// "Save a copy". SDL shows Android's save dialog (ACTION_CREATE_DOCUMENT) and calls OnSaveChosen on
// Android's UI thread with the content:// URI of the new document. A worker thread copies the file
// there, so the UI thread never waits for the copy.
namespace
{
std::mutex s_saveMu;
std::condition_variable s_saveCv;
SaveCopyInfo s_save;
std::filesystem::path s_saveFile;
uintptr_t s_saveRequest = 0;   // counts the dialogs; SDL hands the number back to OnSaveChosen
std::string s_saveFilterPattern;   // the filter of the open dialog
SDL_DialogFileFilter s_saveFilter{};

bool SaveRunning(SaveCopyState s) { return s == SaveCopyState::Waiting || s == SaveCopyState::Copying; }

void SetSaveState(SaveCopyState state, const std::string& name, const std::string& error)
{
    {
        std::lock_guard lk(s_saveMu);
        s_save = { state, name, error };
    }
    s_saveCv.notify_all();
}

// A pending Java exception ends the JNI calls: clears it and returns true
bool JavaFailed(JNIEnv* env)
{
    if (!env->ExceptionCheck()) return false;
    env->ExceptionClear();
    return true;
}

jmethodID Method(JNIEnv* env, jobject obj, const char* name, const char* sig)
{
    jclass c = env->GetObjectClass(obj);
    jmethodID m = c ? env->GetMethodID(c, name, sig) : nullptr;
    return JavaFailed(env) ? nullptr : m;
}

// The file name in a content:// URI: the decoded last path segment, after its last '/' or ':'
// ("primary%3ADownload%2Freport.zip" gives "report.zip").
std::string NameFromUri(const std::string& uri)
{
    std::string seg = uri.substr(0, uri.find_first_of("?#"));
    if (const size_t slash = seg.rfind('/'); slash != std::string::npos) seg.erase(0, slash + 1);
    std::string d;
    for (size_t i = 0; i < seg.size(); i++)
    {
        auto hex = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        if (seg[i] == '%' && i + 2 < seg.size() && hex(seg[i + 1]) >= 0 && hex(seg[i + 2]) >= 0)
        {
            d += (char)(hex(seg[i + 1]) * 16 + hex(seg[i + 2]));
            i += 2;
        }
        else d += seg[i];
    }
    if (const size_t cut = d.find_last_of("/:"); cut != std::string::npos && cut + 1 < d.size()) d.erase(0, cut + 1);
    return d;
}

// The name that Android shows for the document (OpenableColumns.DISPLAY_NAME), or "". The URI of
// a document in Downloads often ends with a number only ("msf%3A1000012345").
std::string DisplayName(const std::string& uri)
{
    JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
    if (!env) return {};
    if (env->PushLocalFrame(16) != JNI_OK)
    {
        JavaFailed(env);
        return {};
    }
    std::string name;
    do
    {
        jobject activity = (jobject)SDL_GetAndroidActivity();
        if (JavaFailed(env) || !activity) break;
        jclass uriClass = env->FindClass("android/net/Uri");
        if (JavaFailed(env) || !uriClass) break;
        jmethodID parse = env->GetStaticMethodID(uriClass, "parse", "(Ljava/lang/String;)Landroid/net/Uri;");
        if (JavaFailed(env) || !parse) break;
        jstring uriText = env->NewStringUTF(uri.c_str());
        if (JavaFailed(env) || !uriText) break;
        jobject juri = env->CallStaticObjectMethod(uriClass, parse, uriText);
        if (JavaFailed(env) || !juri) break;
        jmethodID getResolver = Method(env, activity, "getContentResolver", "()Landroid/content/ContentResolver;");
        if (!getResolver) break;
        jobject resolver = env->CallObjectMethod(activity, getResolver);
        if (JavaFailed(env) || !resolver) break;
        jmethodID query = Method(env, resolver, "query",
                                 "(Landroid/net/Uri;[Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;Ljava/lang/String;)"
                                 "Landroid/database/Cursor;");
        if (!query) break;
        jclass stringClass = env->FindClass("java/lang/String");
        if (JavaFailed(env) || !stringClass) break;
        jstring column = env->NewStringUTF("_display_name");
        if (JavaFailed(env) || !column) break;
        jobjectArray projection = env->NewObjectArray(1, stringClass, column);
        if (JavaFailed(env) || !projection) break;
        jobject cursor = env->CallObjectMethod(resolver, query, juri, projection, nullptr, nullptr, nullptr);
        if (JavaFailed(env) || !cursor) break;
        jmethodID moveToFirst = Method(env, cursor, "moveToFirst", "()Z");
        jmethodID getString = moveToFirst ? Method(env, cursor, "getString", "(I)Ljava/lang/String;") : nullptr;
        if (getString && env->CallBooleanMethod(cursor, moveToFirst) && !JavaFailed(env))
        {
            auto text = (jstring)env->CallObjectMethod(cursor, getString, (jint)0);
            if (!JavaFailed(env) && text)
                if (const char* chars = env->GetStringUTFChars(text, nullptr))
                {
                    name = chars;
                    env->ReleaseStringUTFChars(text, chars);
                }
        }
        JavaFailed(env);
        if (jmethodID close = Method(env, cursor, "close", "()V"))
        {
            env->CallVoidMethod(cursor, close);
            JavaFailed(env);
        }
    } while (false);
    env->PopLocalFrame(nullptr);
    return name;
}

// SDL's Java code gives Android's save dialog no file name. MainActivity.setSaveFileName (if the
// app has it) passes the name on as the dialog's EXTRA_TITLE.
void SetSaveName(const std::string& name)
{
    JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
    if (!env) return;
    if (env->PushLocalFrame(8) != JNI_OK)
    {
        JavaFailed(env);
        return;
    }
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!JavaFailed(env) && activity)
    {
        if (jmethodID set = Method(env, activity, "setSaveFileName", "(Ljava/lang/String;)V"))
        {
            jstring text = env->NewStringUTF(name.c_str());
            if (!JavaFailed(env) && text)
            {
                env->CallVoidMethod(activity, set, text);
                JavaFailed(env);
            }
        }
        else
        {
            static std::once_flag s_logged;
            std::call_once(s_logged, [] { LOG_WARN("save a copy: the activity has no setSaveFileName: the dialog suggests no file name"); });
        }
    }
    env->PopLocalFrame(nullptr);
}

void CopyToUri(const std::filesystem::path& file, const std::string& uri)
{
    Host_SetThreadName("save-copy");
    std::string name = DisplayName(uri);
    if (name.empty()) name = NameFromUri(uri);
    {
        std::lock_guard lk(s_saveMu);
        s_save.name = name;
    }
    std::string error;
    uint64_t bytes = 0;
    if (FILE* in = fopen(file.c_str(), "rb"))
    {
        // SDL opens the document through Android's ContentResolver ("wb" truncates it)
        if (SDL_IOStream* out = SDL_IOFromFile(uri.c_str(), "wb"))
        {
            std::vector<char> buf(1 << 20);
            for (;;)
            {
                const size_t n = fread(buf.data(), 1, buf.size(), in);
                if (n == 0)
                {
                    if (ferror(in)) error = "Reading " + file.filename().string() + " failed.";
                    break;
                }
                if (SDL_WriteIO(out, buf.data(), n) != n)
                {
                    error = std::string("Writing the copy failed (") + SDL_GetError() + ").";
                    break;
                }
                bytes += n;
            }
            if (!SDL_CloseIO(out) && error.empty()) error = std::string("Writing the copy failed (") + SDL_GetError() + ").";
        }
        else
            error = std::string("The chosen file cannot be written (") + SDL_GetError() + ").";
        fclose(in);
    }
    else
        error = "Cannot read " + file.string() + " (" + strerror(errno) + ").";
    if (error.empty())
    {
        LOG_INFO("save a copy: saved {} as \"{}\" ({} bytes)", file.string(), name, bytes);
        SetSaveState(SaveCopyState::Done, name, "");
    }
    else
    {
        LOG_WARN("save a copy: {} as \"{}\": {}", file.string(), name, error);
        SetSaveState(SaveCopyState::Failed, name, error);
    }
}

// Takes the dialog's answer for request id: true when that dialog is the one that waits. A late
// answer (WatchSaveDialog has given up on it) changes nothing. file: the file to copy.
bool TakeAnswer(uintptr_t id, SaveCopyState state, const std::string& name, const std::string& error, std::filesystem::path* file = nullptr)
{
    {
        std::lock_guard lk(s_saveMu);
        if (id != s_saveRequest || s_save.state != SaveCopyState::Waiting)
        {
            LOG_INFO("save a copy: a late answer of Android's save dialog is ignored");
            return false;
        }
        s_save = { state, name, error };
        if (file) *file = s_saveFile;
    }
    s_saveCv.notify_all();
    return true;
}

// SDL calls this on Android's UI thread, or at once when the dialog cannot open
void OnSaveChosen(void* userdata, const char* const* files, int)
{
    const uintptr_t id = (uintptr_t)userdata;
    if (!files)
    {
        const char* e = SDL_GetError();
        const std::string error = e && *e ? std::string("Android's save dialog did not open (") + e + ")." : "Android's save dialog did not open.";
        if (TakeAnswer(id, SaveCopyState::Failed, "", error)) LOG_WARN("save a copy: {}", error);
        return;
    }
    if (!files[0])
    {
        if (TakeAnswer(id, SaveCopyState::Cancelled, "", "")) LOG_INFO("save a copy: cancelled");
        return;
    }
    const std::string uri = files[0];
    std::filesystem::path file;
    if (!TakeAnswer(id, SaveCopyState::Copying, NameFromUri(uri), "", &file)) return;
    try
    {
        std::thread(CopyToUri, file, uri).detach();
    }
    catch (const std::system_error& e)
    {
        SetSaveState(SaveCopyState::Failed, NameFromUri(uri), std::string("Cannot start the copy (") + e.what() + ").");
    }
}

// True when the app's activity has the window focus: neither another activity (the save dialog)
// nor a dialog of the app is in front. False when Java cannot be asked.
bool AppHasFocus()
{
    JNIEnv* env = (JNIEnv*)SDL_GetAndroidJNIEnv();
    if (!env) return false;
    if (env->PushLocalFrame(4) != JNI_OK)
    {
        JavaFailed(env);
        return false;
    }
    bool focus = false;
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (!JavaFailed(env) && activity)
        if (jmethodID m = Method(env, activity, "hasWindowFocus", "()Z"))
        {
            focus = env->CallBooleanMethod(activity, m);
            if (JavaFailed(env)) focus = false;
        }
    env->PopLocalFrame(nullptr);
    return focus;
}

// Android can drop the save dialog's answer: SDL then never calls OnSaveChosen. While the dialog
// is open, the app has no window focus. When the app has had the focus for 5 s after the dialog
// closed, or the dialog has not taken the focus within 30 s, request id counts as cancelled. The
// dialog counts as open after 3 checks without focus in a row: a message box that is closing takes
// the focus for a moment too.
void WatchSaveDialog(uintptr_t id)
{
    using namespace std::chrono;
    Host_SetThreadName("save-watch");
    const auto start = steady_clock::now();
    auto focusSince = start;
    bool opened = false, hadFocus = false;
    int unfocused = 0;   // checks without focus in a row
    for (;;)
    {
        {
            std::unique_lock lk(s_saveMu);
            if (s_saveCv.wait_for(lk, milliseconds(250), [&] { return id != s_saveRequest || s_save.state != SaveCopyState::Waiting; }))
                return;
        }
        const auto now = steady_clock::now();
        if (!AppHasFocus())
        {
            if (++unfocused >= 3) opened = true;
            hadFocus = false;
            continue;
        }
        unfocused = 0;
        if (!hadFocus) focusSince = now;
        hadFocus = true;
        const bool answerLost = opened && now - focusSince >= seconds(5);
        const bool neverOpened = !opened && now - start >= seconds(30);
        if (!answerLost && !neverOpened) continue;
        {
            std::lock_guard lk(s_saveMu);
            if (id != s_saveRequest || s_save.state != SaveCopyState::Waiting) return;
            s_save = { SaveCopyState::Cancelled, "", "" };
        }
        s_saveCv.notify_all();
        LOG_WARN("save a copy: {}; counted as cancelled", answerLost ? "Android gave no answer from the save dialog" : "the save dialog did not open");
        return;
    }
}

// False while another copy runs
bool StartSaveCopy(const std::filesystem::path& file, const std::string& suggestedName)
{
    uintptr_t id;
    {
        std::lock_guard lk(s_saveMu);
        if (SaveRunning(s_save.state)) return false;
        s_save = { SaveCopyState::Waiting, "", "" };
        s_saveFile = file;
        id = ++s_saveRequest;
    }
    LOG_INFO("save a copy: asking where to save {}", file.string());
    // The dialog is a JNI call. Android takes the MIME type of the filter's extension (a .zip file
    // gets application/zip); an extension that Android does not know gives any type.
    Host_RunOnPlainThread([&] {
        SetSaveName(suggestedName);
        const std::string ext = std::filesystem::path(suggestedName).extension().string();
        s_saveFilterPattern = ext.size() > 1 ? ext.substr(1) : "*";
        s_saveFilter = { "File", s_saveFilterPattern.c_str() };
        SDL_ShowSaveFileDialog(OnSaveChosen, (void*)id, nullptr, &s_saveFilter, 1, suggestedName.c_str());
    });
    try
    {
        std::thread(WatchSaveDialog, id).detach();
    }
    catch (const std::system_error&)
    {
        LOG_WARN("save a copy: cannot watch the save dialog; a lost answer keeps the copy waiting");
    }
    return true;
}
}   // namespace

void Host_SaveCopyAs(const std::filesystem::path& file, const std::string& suggestedName) { StartSaveCopy(file, suggestedName); }

SaveCopyInfo Host_SaveCopyGet()
{
    std::lock_guard lk(s_saveMu);
    return s_save;
}

bool Host_SaveCopyAsWait(const std::filesystem::path& file, const std::string& suggestedName, std::string& error)
{
    error.clear();
    if (!StartSaveCopy(file, suggestedName))
    {
        error = "Another copy is being saved.";
        return false;
    }
    std::unique_lock lk(s_saveMu);
    s_saveCv.wait(lk, [] { return !SaveRunning(s_save.state); });
    error = s_save.error;
    return s_save.state == SaveCopyState::Done;
}
#else
bool Host_CanRestart() { return true; }
void Host_RunOnPlainThread(const std::function<void()>& fn) { fn(); }
std::filesystem::path Host_DropFolder() { return {}; }

void Host_SaveCopyAs(const std::filesystem::path&, const std::string&) {}
SaveCopyInfo Host_SaveCopyGet() { return {}; }
bool Host_SaveCopyAsWait(const std::filesystem::path&, const std::string&, std::string& error)
{
    error = "Saving a copy is only available on Android.";
    return false;
}
#endif

bool Host_Restart(const char* extraArg)
{
#ifdef __ANDROID__
    (void)extraArg;
    return false;   // Host_CanRestart
#else
    std::vector<std::string> args = s_args;
    if (extraArg && std::find(args.begin(), args.end(), extraArg) == args.end()) args.push_back(extraArg);
    std::string exe = Host_ExePath().string();
    std::vector<char*> av;
    for (auto& a : args) av.push_back(a.data());
    av.push_back(nullptr);
    // posix_spawn rather than fork + exec: nothing runs in a forked copy of this
    // multi-threaded process (no allocation between fork and exec)
    pid_t pid;
    return posix_spawn(&pid, exe.c_str(), nullptr, nullptr, av.data(), environ) == 0;
#endif
}
#endif
