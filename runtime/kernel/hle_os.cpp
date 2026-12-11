// High-level replacements for a few SDK functions that only exist for debugging output.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../cpu/cpu.h"
#include <cstring>

#include <string>

// Minimal guest printf: pulls integer arguments from r[firstGpr..10] then the
// stack overflow area, floating point arguments from f1..f8. A 64-bit integer (ll, q, j) uses
// the next register pair that starts at an odd register (r5:r6, r7:r8, r9:r10), or else an
// 8-byte stack slot, as the PowerPC EABI passes it.
std::string GuestFormat(PPCContext& ctx, uint32_t fmtAddr, int firstGpr)
{
    std::string out;
    int gpr = firstGpr, fpr = 1;
    uint32_t stackArg = ctx.r[1] + 8;
    auto nextInt = [&]() -> uint32_t {
        if (gpr <= 10) return ctx.r[gpr++];
        uint32_t v = Read32(stackArg);
        stackArg += 4;
        return v;
    };
    auto nextLong = [&]() -> uint64_t {
        if ((gpr & 1) == 0) gpr++;
        if (gpr <= 9)
        {
            uint64_t v = ((uint64_t)ctx.r[gpr] << 32) | ctx.r[gpr + 1];
            gpr += 2;
            return v;
        }
        gpr = 11;
        stackArg = (stackArg + 7) & ~7u;
        uint64_t v = Read64(stackArg);
        stackArg += 8;
        return v;
    };
    auto nextDouble = [&]() -> double {
        if (fpr <= 8) return ctx.f[fpr++].f64;
        stackArg = (stackArg + 7) & ~7u;
        uint64_t b = Read64(stackArg);
        stackArg += 8;
        double d;
        memcpy(&d, &b, 8);
        return d;
    };
    const char* f = (const char*)GuestPtr(fmtAddr);
    for (int guard = 0; *f && guard < 4096; guard++, f++)
    {
        if (*f != '%')
        {
            out += *f;
            continue;
        }
        std::string spec = "%";
        f++;
        while (*f && strchr("-+ #0123456789.*", *f))
        {
            if (*f == '*') spec += std::to_string((int32_t)nextInt());
            else spec += *f;
            f++;
        }
        // length: h and hh go to the host; l, z and t are 32 bits on the Wii and L (long double)
        // is a double, so they change nothing; ll, q and j are 64 bits
        std::string half;
        int longs = 0;
        bool wide = false;
        while (*f && strchr("hlLqzjt", *f))
        {
            if (*f == 'h') { if (half.size() < 2) half += 'h'; }
            else if (*f == 'l') longs++;
            else if (*f == 'q' || *f == 'j') wide = true;
            f++;
        }
        if (longs >= 2) wide = true;
        char conv = *f;
        char buf[512];
        switch (conv)
        {
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'o':
            if (wide)
            {
                spec += "ll";
                spec += conv;
                snprintf(buf, sizeof(buf), spec.c_str(), (unsigned long long)nextLong());
            }
            else
            {
                spec += half;
                spec += conv;
                snprintf(buf, sizeof(buf), spec.c_str(), nextInt());
            }
            out += buf;
            break;
        case 'c':
            spec += conv;
            snprintf(buf, sizeof(buf), spec.c_str(), nextInt());
            out += buf;
            break;
        case 'p':
            snprintf(buf, sizeof(buf), "%08x", nextInt());
            out += buf;
            break;
        case 's':
        {
            uint32_t a = nextInt();
            spec += 's';
            snprintf(buf, sizeof(buf), spec.c_str(), a ? (const char*)GuestPtr(a) : "(null)");
            out += buf;
            break;
        }
        case 'f': case 'F': case 'e': case 'E': case 'g': case 'G':
            spec += conv;
            snprintf(buf, sizeof(buf), spec.c_str(), nextDouble());
            out += buf;
            break;
        case '%':
            out += '%';
            break;
        case 0:
            return out;
        default:
            out += spec;
            out += conv;
            break;
        }
    }
    return out;
}

static void TrimNewline(std::string& s)
{
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
}

// OSReport(const char* fmt, ...)
PPC_OVERRIDE(OSReport)
{
    std::string s = GuestFormat(ctx, ctx.r[3], 4);
    TrimNewline(s);
    if (!s.empty()) LOG_INFO("[OSReport] {}", s);
}

// OSPanic(const char* file, int line, const char* fmt, ...)
PPC_OVERRIDE(OSPanic)
{
    std::string s = GuestFormat(ctx, ctx.r[5], 6);
    TrimNewline(s);
    FATAL("OSPanic {}:{}: {}", (const char*)GuestPtr(ctx.r[3]), ctx.r[4], s);
}

// OSFatal(GXColor fg, GXColor bg, const char* msg)
PPC_OVERRIDE(OSFatal)
{
    std::string s = (const char*)GuestPtr(ctx.r[5]);
    FATAL("OSFatal (called from {:08x}): {}", ctx.lr, s);
}

// u32 VIGetRetraceCount(void). The game reads this in a loop until a number of retraces occurred.
// When the value does not change, the override sleeps until the next interrupt, and the host core
// is free.
#include "scheduler.h"
PPC_OVERRIDE(VIGetRetraceCount)
{
    static uint32_t last = ~0u, repeats = 0;
    PPC_ORIGINAL(VIGetRetraceCount);
    if (ctx.r[3] != last)
    {
        last = ctx.r[3];
        repeats = 0;
    }
    else if (++repeats > 64 && (ctx.msr & 0x8000))
        Sched_IdleWait();
}

// void Thread_SleepOrYield(const u64* ms). The frame limiter of the game (FrameTimer_Update
// 0x803C2BA0) calls it with a duration of zero in a loop until the frame is complete: 33.3 ms, or
// 16.7 ms at 60 fps. A duration of zero is OSYieldThread, which returns immediately if no other
// thread is ready. On the host, this loop would use one core at 100%.
//
// The override reads the frame timer to calculate the remaining time. FrameTimer is at App+0x210:
// start ticks at +0, accumulated ticks at +8, ms per tick at +0x14, target ms at +0x1C. If more
// than 1.5 ms remain, the host sleeps until 1 ms before the end of the frame. An interrupt or a
// scheduled event stops the sleep. The original loop does the last part, so the frame ends at the
// correct time. Other callers do not change.
static double FrameLimiterRemainingMs()
{
    uint32_t app = Read32(GameAddr(GA::AppInstance));
    bool mem1 = app >= 0x80000000u && app < 0x81800000u, mem2 = app >= 0x90000000u && app < 0x94000000u;
    if (!mem1 && !mem2) return 0;
    uint32_t ft = app + 0x210;
    uint64_t start = Read64(ft), acc = Read64(ft + 8);
    uint32_t sb = Read32(ft + 0x14), tb = Read32(ft + 0x1C);
    float scale, target;
    memcpy(&scale, &sb, 4);
    memcpy(&target, &tb, 4);
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        LOG_INFO("frame limiter: App {:08x}, start {:x}, ms/tick {}, target {} ms", app, start, scale, target);
    }
    if (start == 0 || !(scale > 0.0f && scale < 1.0f) || !(target > 5.0f && target < 70.0f)) return 0;   // not as expected: plain yield
    uint64_t now = Timebase_Now();
    double elapsed = (double)(acc + (now - start)) * scale;
    return target - elapsed;
}

PPC_OVERRIDE(Thread_SleepOrYield)
{
    uint32_t arg = ctx.r[3];
    PPC_ORIGINAL(Thread_SleepOrYield);
    if (arg != GameAddr(GA::FrameLimiterYieldMs) || Read32(arg) != 0 || Read32(arg + 4) != 0 || !(ctx.msr & 0x8000)) return;
    double remaining = FrameLimiterRemainingMs();
    if (remaining > 1.5) Sched_IdleWaitFor((uint64_t)((remaining - 1.0) * 1e6));
}
