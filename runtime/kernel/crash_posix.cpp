// Crash reporting on POSIX systems: fatal signals are logged with the guest function and
// a host backtrace. The watchdog logs the status line and freezes like on Windows, but
// without sampling where the game thread is (no thread suspension here).
#include "crash.h"
#include "host.h"
#include "../log.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <csignal>
#include <cstring>
#include <thread>
#include <unistd.h>
#ifdef __ANDROID__
// Android 11 (API 30) has no backtrace() (it comes with API 33)
#include <algorithm>
#include <cinttypes>
#include <csetjmp>
#include <cstdarg>
#include <cstdio>
#include <dlfcn.h>
#include <unwind.h>
#else
#include <execinfo.h>
#endif

extern bool g_noMessageBox;
extern uint32_t g_framesPresented;
void Crash_CpuUsage(double& game, double& gx, double& process) { game = gx = process = 0; }
bool g_profileGX = false;   // --profile-gx (Windows only)

namespace
{
void WriteRaw(const char* s) { (void)!write(STDERR_FILENO, s, strlen(s)); }

#ifdef __ANDROID__
// Android's handler only uses async-signal-safe calls, or calls that are safe in practice and
// guarded: no allocation, no std::format, no wait for the log's lock (Log_WriteSignalSafe). A crash
// inside malloc or Log_Write then cannot hang it before it hands over to debuggerd.
struct sigaction s_previous[NSIG];   // the handlers before ours (debuggerd's on Android)
std::atomic<pid_t> s_crashTid{ 0 };  // the thread in the handler
volatile sig_atomic_t s_crashSig = 0;
sigjmp_buf s_detailJump;             // back to the handler after a fault in the stack walk
std::atomic<bool> s_detailArmed{ false };
char s_line[640];                    // only the thread in s_crashTid uses it
constexpr char kPrefix[] = "[E crash] ";
constexpr size_t kPrefixLen = sizeof(kPrefix) - 1;

// One line into the log, after kPrefix; vsnprintf only formats here
__attribute__((format(printf, 1, 2))) void SafeLine(const char* fmt, ...)
{
    memcpy(s_line, kPrefix, kPrefixLen);
    va_list args;
    va_start(args, fmt);
    const size_t room = sizeof(s_line) - kPrefixLen - 2;   // the line break and the terminator
    int n = vsnprintf(s_line + kPrefixLen, room + 1, fmt, args);
    va_end(args);
    n = n < 0 ? 0 : std::min<int>(n, (int)room);
    s_line[kPrefixLen + n] = '\n';
    s_line[kPrefixLen + n + 1] = 0;
    Log_WriteSignalSafe(s_line);
}

const char* SignalName(int sig)
{
    switch (sig)
    {
    case SIGSEGV: return "SIGSEGV, bad memory access";
    case SIGBUS: return "SIGBUS, bad memory access";
    case SIGILL: return "SIGILL, illegal instruction";
    case SIGFPE: return "SIGFPE, arithmetic error";
    case SIGABRT: return "SIGABRT, abort";
    case SIGTRAP: return "SIGTRAP, trap instruction";
    default: return "signal";
    }
}

struct Frames
{
    uintptr_t pc[64];
    int count = 0;
};

_Unwind_Reason_Code AddFrame(_Unwind_Context* ctx, void* arg)
{
    Frames* f = (Frames*)arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc)
    {
        if (f->count == 64) return _URC_END_OF_STACK;
        f->pc[f->count++] = pc;
    }
    return _URC_NO_REASON;
}

// "libmain.so+0x1234 (Function+0x10)": the offset in the file is what llvm-symbolizer and
// ndk-stack need. The name stays mangled (no allocation here); c++filt makes it readable.
void LogHostAddress(const char* what, uintptr_t pc)
{
    Dl_info info{};
    if (!pc || !dladdr((void*)pc, &info) || !info.dli_fname)
    {
        SafeLine("  %s: %#" PRIxPTR, what, pc);
        return;
    }
    const char* file = strrchr(info.dli_fname, '/');
    file = file ? file + 1 : info.dli_fname;
    const uintptr_t offset = pc - (uintptr_t)info.dli_fbase;
    if (!info.dli_sname) SafeLine("  %s: %s+%#" PRIxPTR, what, file, offset);
    else SafeLine("  %s: %s+%#" PRIxPTR " (%s+%#" PRIxPTR ")", what, file, offset, info.dli_sname, pc - (uintptr_t)info.dli_saddr);
}

// Gives the signal to the handler from before (debuggerd): it writes a tombstone and Android shows
// that the app stopped. A fault happens again when the handler returns; a signal from kill() or
// abort() is sent again.
void HandOver(int sig, const siginfo_t* info)
{
    WriteRaw("MyRecompAgents crashed\n");
    sigaction(sig, &s_previous[sig], nullptr);
    if (info->si_code <= 0) raise(sig);
}

// SIGALRM: the stack walk hangs (a lock that the crashed thread or another thread holds, in
// dladdr or the unwinder). Hands the crash over from here.
void OnHandlerHung(int, siginfo_t*, void*)
{
    Log_WriteSignalSafe("[E crash]   (the crash handler hung: the rest of the stack is missing)\n");
    const int sig = s_crashSig;
    sigaction(sig, &s_previous[sig], nullptr);
    raise(sig);
    _exit(4);
}
#endif

#ifdef __ANDROID__
void OnFatalSignal(int sig, siginfo_t* info, void* uctx)
{
    const pid_t tid = gettid();
    pid_t first = 0;
    if (!s_crashTid.compare_exchange_strong(first, tid))
    {
        // A fault in the stack walk below (SA_NODEFER lets it in): back to the handler, which
        // hands over.
        if (first == tid && s_detailArmed.exchange(false)) siglongjmp(s_detailJump, 1);
        if (first == tid) _exit(3);
        // Another thread crashed at the same time: the first one hands over, which ends the
        // process (OnHandlerHung if it hangs).
        for (;;) sleep(1);
    }
    s_crashSig = sig;
    uintptr_t pc = 0;
#if defined(__x86_64__)
    pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.pc;
#endif
    // First the line and the marker for the next start (Log_PreviousRunFailed): async-signal-safe
    SafeLine("=== fatal signal %d (%s) at pc=%" PRIxPTR " (fault addr %p) ===", sig, SignalName(sig), pc, info->si_addr);
    Log_MarkRunFailed(s_line + kPrefixLen);
    // Then the details. A fault in them jumps back here; a hang ends after 5 s (OnHandlerHung).
    struct sigaction alarmAction;
    memset(&alarmAction, 0, sizeof(alarmAction));
    alarmAction.sa_sigaction = OnHandlerHung;
    alarmAction.sa_flags = SA_SIGINFO;
    sigemptyset(&alarmAction.sa_mask);
    sigaction(SIGALRM, &alarmAction, nullptr);
    alarm(5);
    if (sigsetjmp(s_detailJump, 1) == 0)
    {
        s_detailArmed = true;
        SafeLine("  in guest function ~fn_%08X", Crash_GuestFunctionForHost(pc));
        // The faulting place first (the unwinder may not get past the signal frame), then the stack
        // as the unwinder sees it from this handler.
        LogHostAddress("pc", pc);
#if defined(__aarch64__)
        LogHostAddress("lr", (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.regs[30]);
#endif
        Frames frames;
        _Unwind_Backtrace(AddFrame, &frames);
        char what[24];
        for (int i = 0; i < frames.count; i++)
        {
            snprintf(what, sizeof(what), "host frame %2d", i);
            LogHostAddress(what, frames.pc[i]);
        }
        s_detailArmed = false;
    }
    else
        Log_WriteSignalSafe("[E crash]   (a second fault in the crash handler: the rest of the stack is missing)\n");
    alarm(0);
    // No message box here (Java from a signal handler)
    HandOver(sig, info);
}
#else
void OnFatalSignal(int sig, siginfo_t* info, void* uctx)
{
    static std::atomic<bool> inHandler{ false };
    if (inHandler.exchange(true)) _exit(3);
    uintptr_t pc = 0;
#if defined(__x86_64__)
    pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.gregs[REG_RIP];
#elif defined(__aarch64__)
    pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.pc;
#endif
    // not async-signal-safe, but the process is going down anyway
    LOG_ERROR("=== fatal signal {} ({}) at pc={:x} (fault addr {}) ===", sig, strsignal(sig), pc, info->si_addr);
    LOG_ERROR("  in guest function ~fn_{:08X}", Crash_GuestFunctionForHost(pc));
    void* frames[64];
    int n = backtrace(frames, 64);
    if (char** names = backtrace_symbols(frames, n))
    {
        for (int i = 0; i < n; i++) LOG_ERROR("  host frame {:2}: {}", i, names[i]);
        free(names);
    }
    else
        backtrace_symbols_fd(frames, n, STDERR_FILENO);
    if (!g_noMessageBox) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MyRecomp - Agents", "The game crashed. See MyRecompAgents.log for details.", nullptr);
    WriteRaw("MyRecompAgents crashed\n");
    _exit(2);
}
#endif
}   // namespace

// Once: a second sigaction would store this handler as the one before it. Android: main.cpp calls
// it at the start too, so crashes in the launcher (a GPU driver that fails in DXVK) leave the marker
// and the log lines; the guest function lookup gives 0 before Crash_BuildMap.
void Crash_InstallSignalHandlers()
{
    static bool s_installed = false;
    if (s_installed) return;
    s_installed = true;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = OnFatalSignal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
#ifdef __ANDROID__
    // a fault in the handler's stack walk enters the handler again, which jumps back (OnFatalSignal)
    sa.sa_flags |= SA_NODEFER;
#endif
    sigemptyset(&sa.sa_mask);
    // the handler runs on its own stack, so a guest stack overflow is reported too
    static uint8_t altStack[256 * 1024];
    stack_t ss{ altStack, 0, sizeof(altStack) };
    sigaltstack(&ss, nullptr);
#ifdef __ANDROID__
    // SIGABRT too: an exception that nothing catches (DXVK throws on Vulkan errors) ends in abort().
    // SIGTRAP: __builtin_trap and brk on arm64.
    for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP }) sigaction(sig, &sa, &s_previous[sig]);
#else
    for (int sig : { SIGSEGV, SIGBUS, SIGILL, SIGFPE }) sigaction(sig, &sa, nullptr);
#endif
}

void Crash_Init()
{
    Crash_BuildMap();
    Crash_InstallSignalHandlers();
}

void Crash_StartWatchdog()
{
    std::thread([] {
        Host_SetThreadName("watchdog");
        uint32_t lastFrames = 0;
        for (;;)
        {
            Host_SleepMs(3000);
            Crash_LogStatus(lastFrames);
            if (g_framesPresented == lastFrames) Crash_LogFreeze("(not sampled on this platform)");
            lastFrames = g_framesPresented;
        }
    }).detach();
}

void Crash_SetWatch(uint32_t addr) { LOG_WARN("--watch {:08x}: write watches are only available on Windows", addr); }
void Crash_SampleSlowGuest() {}
void Crash_StartProfiler(int, int) { LOG_WARN("--profile: the sampling profiler is only available on Windows"); }
