// Crash reporting and diagnostics shared by all platforms: host -> guest function lookup,
// the guest thread dump, the periodic status line and the "no new frames" report.
#include "crash.h"
#include "host.h"
#include "threads.h"
#include "memory.h"
#include "../log.h"
#include "../cpu/cpu.h"
#include "../region.h"
#include "../game_addrs.h"

#include <algorithm>
#include <format>
#include <string>
#include <vector>

extern uint32_t g_framesPresented;

static std::vector<std::pair<uintptr_t, uint32_t>> s_hostToGuest;

void Crash_BuildMap()
{
    for (const PPCFuncMapping* m = Region_Code().funcs; m->host; m++)
        s_hostToGuest.push_back({ (uintptr_t)m->host, m->guest });
    std::sort(s_hostToGuest.begin(), s_hostToGuest.end());
}

uint32_t Crash_GuestFunctionForHost(uintptr_t rip)
{
    auto it = std::upper_bound(s_hostToGuest.begin(), s_hostToGuest.end(), std::make_pair(rip, 0xFFFFFFFFu));
    if (it == s_hostToGuest.begin()) return 0;
    --it;
    return it->second;
}

// Walk the OS active thread queue and print each thread with a back-chain trace.
void Crash_DumpThreads()
{
    LOG_INFO("  scheduler: disabled={} runQueueHint={} runQueueBits={:08x}", (int32_t)Read32(GameAddr(GA::OSRescheduleCount)),
             Read32(GameAddr(GA::OSRunQueueHint)), Read32(GameAddr(GA::OSRunQueueBits)));
    uint32_t t = Read32(0x800000DC);
    for (int n = 0; t && n < 32; n++)
    {
        uint16_t state = Read16(t + 0x2C8);
        int32_t prio = (int32_t)Read32(t + 0x2D0);
        uint32_t queue = Read32(t + 0x2DC);
        uint32_t sp = Read32(t + 4);
        std::string bt;
        uint32_t fp = sp;
        for (int i = 0; i < 10 && fp >= 0x80000000 && fp < 0x81800000; i++)
        {
            uint32_t next = Read32(fp);
            if (next < 0x80000000 || next >= 0x81800000) break;
            bt += std::format("{:08x} ", Read32(next + 4));
            fp = next;
        }
        LOG_INFO("  thread {:08x} state={} prio={} queue={:08x} sp={:08x} lr={:08x} lr-chain: {}", t, state, prio, queue, sp,
                 Read32(t + 0x84), bt);
        t = Read32(t + 0x2FC);
    }
}


// The status line the watchdog logs every few seconds (frame rate, VI rate, audio).
void Crash_LogStatus(uint32_t lastFrames)
{
    extern uint32_t g_viFieldCount;
        {
            extern int g_audioPeak;
            static uint32_t lastFields = 0;
            static uint64_t lastCounter = 0;
            uint64_t q = Host_Counter();
            double secs = lastCounter ? (double)(q - lastCounter) / Host_CounterFreq() : 3.0;
            lastCounter = q;
            extern int g_audioUnderruns, g_audioDrops, g_audioRepeats;
            extern uint64_t g_audioFrames;
            static uint64_t lastAudio = 0;
            LOG_INFO("status: {:.1f} fps, VI {:.2f} Hz, audio peak {} underruns {} drops {} repeats {} rate {:.0f} Hz", (g_framesPresented - lastFrames) / secs,
                     (g_viFieldCount - lastFields) / secs, g_audioPeak, g_audioUnderruns, g_audioDrops, g_audioRepeats, (g_audioFrames - lastAudio) / secs);
            g_audioRepeats = 0;
            lastAudio = g_audioFrames;
            extern void Video_FrameTimeStats(float& p50, float& p99, float& worst, int& count, int& hitches);
            extern void Crash_CpuUsage(double& game, double& gx, double& process);
            extern void Render_GpuTimeStats(float& avg, float& worst, int& count);
            float p50, p99, worst, gpuAvg, gpuMax;
            int count, hitches, gpuCount;
            double cpuGame, cpuGx, cpuProc;
            Video_FrameTimeStats(p50, p99, worst, count, hitches);
            Crash_CpuUsage(cpuGame, cpuGx, cpuProc);
            Render_GpuTimeStats(gpuAvg, gpuMax, gpuCount);
            LOG_INFO("perf: frame p50 {:.1f} p99 {:.1f} max {:.1f} ms ({} frames, {} over 1.5x); cpu game {:.0f}% gx {:.0f}% "
                     "process {:.0f}% (of one core); gpu span {:.2f} ms avg {:.2f} max (upper bound of GPU work)", p50, p99, worst, count, hitches, cpuGame,
                     cpuGx, cpuProc, gpuAvg, gpuMax);
            g_audioUnderruns = g_audioDrops = 0;
            lastFields = g_viFieldCount;
            g_audioPeak = 0;
        }
}

// What the game was doing when no frame was presented for a watchdog period.
void Crash_LogFreeze(const std::string& samples)
{
    extern uint32_t g_excCount[16];
    extern uint32_t PI_Read32(uint32_t off);
    extern uint32_t g_viFieldCount;
    {
            LOG_INFO("watchdog: no new frames; guest at: {}", samples);
            LOG_INFO("  exceptions: ext={} dec={}  PI cause={:08x} mask={:08x}  VI fields={}  curThread={:08x}", g_excCount[4], g_excCount[8],
                     PI_Read32(0), PI_Read32(4), g_viFieldCount, Read32(0x800000E4));
            extern uint16_t VI_Read16(uint32_t off);
            LOG_INFO("  VI: DI0={:04x}{:04x} DI1={:04x}{:04x} DI2={:04x}{:04x} DI3={:04x}{:04x} vtr={:04x} dcr={:04x} beam={}", VI_Read16(0x30), VI_Read16(0x32),
                     VI_Read16(0x34), VI_Read16(0x36), VI_Read16(0x38), VI_Read16(0x3A), VI_Read16(0x3C), VI_Read16(0x3E), VI_Read16(0), VI_Read16(2), VI_Read16(0x2C));
            bool armed; extern uint64_t Dec_Deadline(bool*); uint64_t dl = Dec_Deadline(&armed);
            LOG_INFO("  DEC armed={} remaining={}", armed, (int64_t)(dl - Timebase_Now()));
            extern std::string GX_DebugState();
            LOG_INFO("  {}", GX_DebugState());
            if (g_curThread)
            {
                const PPCContext& c = g_curThread->ctx;
                std::string bt;
                uint32_t fp = c.r[1];
                for (int i = 0; i < 12 && fp >= 0x80000000 && fp < 0x93600000; i++) { uint32_t nx = Read32(fp); if (nx < 0x80000000 || nx >= 0x93600000) break; bt += std::format("{:08x} ", Read32(nx + 4)); fp = nx; }
                LOG_INFO("  current fiber: lr={:08x} msr={:08x} r1={:08x} r3={:08x} chain: {}", c.lr, c.msr, c.r[1], c.r[3], bt);
            }
            extern void Crash_DumpThreads();
            Crash_DumpThreads();
        }
}
