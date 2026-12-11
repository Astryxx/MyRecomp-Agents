// /dev/di : disc drive interface
#include "ios.h"
#include "disc.h"
#include "../kernel/memory.h"
#include "../log.h"
#include "../kernel/scheduler.h"
#include "../cpu/ppc_context.h"
#include "../cpu/cpu.h"
#ifdef __ANDROID__
#include "../gx/thread_stack.h"
#endif
#include <thread>
#include <mutex>
#include <deque>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <cstdlib>

#include <vector>

enum DIResult : int32_t
{
    DI_SUCCESS = 1,
    DI_DRIVE_ERROR = 2,
    DI_COVER_CLOSED = 4,
    DI_SECURITY_ERROR = 32,
    DI_BAD_ARGUMENT = 128,
};

static bool s_partitionOpen = true;
static uint32_t s_lastError = 0;   // the system menu opens the partition before it starts the game

static uint64_t ReadTicks(uint32_t len)
{
    // ~10 MB/s plus fixed latency: keeps loading sequences in a realistic order
    return 6000 + (uint64_t)len * 6;
}

// An I/O thread reads the disc files, so that the game thread does not wait for the host.
// Synchronous reads stopped the game thread for some milliseconds and delayed the audio
// interrupts. The game thread gets the completed reads and replies after the modelled latency of
// the drive. One worker keeps the reads in sequence.
namespace
{
struct ReadJob { uint32_t replyAddr; uint64_t pos; uint32_t len; uint32_t outAddr; bool raw; uint64_t readyTb; };
struct ReadDone { uint32_t replyAddr; uint64_t readyTb; bool ok; };
std::mutex s_jobMutex;
std::condition_variable s_jobCv;
std::deque<ReadJob> s_jobs;
std::mutex s_doneMutex;
std::deque<ReadDone> s_done;
std::atomic<bool> s_doneAvail{ false };
bool s_workerStarted = false;
// test aid: BKR_TEST_DISC_ERROR=<seconds> makes every disc read fail from then on
double s_failReadsAfter = -1;
std::chrono::steady_clock::time_point s_start = std::chrono::steady_clock::now();

void ReadWorker()
{
    for (;;)
    {
        ReadJob j;
        {
            std::unique_lock lk(s_jobMutex);
            s_jobCv.wait(lk, [] { return !s_jobs.empty(); });
            j = s_jobs.front();
            s_jobs.pop_front();
        }
        // A raw read (partition table, unencrypted area) returns zeros if the installation has no
        // copy of that area. If the program cannot read a game file, this is a disc read error.
        bool ok = true;
        if (j.raw) Disc_ReadRaw(j.pos, j.len, PhysPtr(j.outAddr));
        else ok = Disc_ReadPartition(j.pos, j.len, PhysPtr(j.outAddr));
        if (s_failReadsAfter >= 0 &&
            std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count() >= s_failReadsAfter)
            ok = false;
        {
            std::lock_guard lk(s_doneMutex);
            s_done.push_back({ j.replyAddr, j.readyTb, ok });
        }
        s_doneAvail = true;
        g_ppcIrqPending = 1;
        Sched_WakeIdle();
    }
}

// game thread (scheduler poll hook)
void DeliverReadCompletions()
{
    if (!s_doneAvail.exchange(false)) return;
    std::deque<ReadDone> done;
    {
        std::lock_guard lk(s_doneMutex);
        done.swap(s_done);
    }
    uint64_t now = Timebase_Now();
    for (auto& d : done)
    {
        // The launcher installs the game data one time, and the program checks it at each start. A
        // read fails only if somebody removes or locks a file during play. The disc error screen
        // of the game does not help there, and it needs the ROM font of the Wii, which the runtime
        // does not have. Thus the program stops with a clear message.
        if (!d.ok)
            FATAL("A game data file could not be read (see MyRecompAgents.log). Start the game "
                  "again: the launcher checks the installed data and can repair it.");
        IOS_SendDelayedReply(d.replyAddr, DI_SUCCESS, d.readyTb > now ? d.readyTb - now : 1);
    }
}

IOSReply QueueRead(const IOSRequest& r, uint64_t pos, uint32_t len, bool raw)
{
    if (!s_workerStarted)
    {
        s_workerStarted = true;
        if (const char* t = getenv("BKR_TEST_DISC_ERROR")) s_failReadsAfter = atof(t);
        Sched_AddPollHook(DeliverReadCompletions);
#ifdef __ANDROID__
        Gx_StartBigStackThread(ReadWorker, "disc reads");   // 8 MiB of stack as on Linux, not the 1 MiB of Android
#else
        std::thread(ReadWorker).detach();
#endif
    }
    {
        std::lock_guard lk(s_jobMutex);
        s_jobs.push_back({ r.addr, pos, len, r.outAddr, raw, Timebase_Now() + ReadTicks(len) });
    }
    s_jobCv.notify_one();
    IOSReply rep;
    rep.pending = true;
    return rep;
}
}   // namespace

class DIDevice : public IOSDevice
{
public:
    DIDevice() : IOSDevice("/dev/di") {}

    IOSReply Ioctl(const IOSRequest& r) override
    {
        uint32_t cmd = Read32(0x80000000 | r.inAddr) >> 24;
        uint32_t in = 0x80000000 | r.inAddr;
        LOG_DEBUG("DI ioctl {:02x} in[{:08x} {:08x} {:08x}] out {:x}", cmd, Read32(in), Read32(in + 4), Read32(in + 8), r.outSize);
        switch (cmd)
        {
        case 0x12:   // inquiry
            memset(PhysPtr(r.outAddr), 0, r.outSize);
            if (r.outSize >= 8) { Write32(0x80000000 | r.outAddr, 0x00000002); Write32(0x80000000 | (r.outAddr + 4), 0x20060526); }
            return { DI_SUCCESS };
        case 0x70:   // read disk id
            memcpy(PhysPtr(r.outAddr), Disc_Header(), std::min<uint32_t>(r.outSize, 0x20));
            return { DI_SUCCESS };
        case 0x71:   // read (decrypted, partition-relative, offset >> 2)
        {
            uint32_t len = Read32(in + 4);
            uint64_t pos = (uint64_t)Read32(in + 8) << 2;
            if (!s_partitionOpen) return { DI_SECURITY_ERROR };
            if (r.outSize < len) return { DI_SECURITY_ERROR };
            LOG_DEBUG("DI read disc {:x} len {:x} -> {:08x}", pos, len, r.outAddr);
            return QueueRead(r, pos, len, false);
        }
        case 0x79:   // wait for cover close
            return { DI_COVER_CLOSED };
        case 0x7A:   // get cover register
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, 0);
            return { DI_SUCCESS };
        case 0x7E:   // notify reset
            return { DI_SUCCESS };
        case 0x83: case 0x84:
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, 0);
            return { DI_SUCCESS };
        case 0x85: case 0x86: case 0x87: case 0x89:
            return { DI_SUCCESS };
        case 0x88:   // get cover status: disc inserted
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, 2);
            return { DI_SUCCESS };
        case 0x8A:   // reset
            return { DI_SUCCESS };
        case 0x8C:   // close partition
            s_partitionOpen = false;
            return { DI_SUCCESS };
        case 0x8D:   // unencrypted read (raw disc)
        {
            uint32_t len = Read32(in + 4);
            uint32_t pos32 = Read32(in + 8);
            if (pos32 >= 0x14000)
            {
                // Out-of-bounds probes (anti-modchip "error #001" check): a single layer
                // disc must fail with "logical block address out of range".
                s_lastError = 0x00052100;
                return { DI_DRIVE_ERROR, false, 20000 };
            }
            uint64_t pos = (uint64_t)pos32 << 2;
            return QueueRead(r, pos, len, true);
        }
        case 0x8E:   // enable DVD video
            return { DI_SUCCESS };
        case 0x95: case 0x96:   // status / control register
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, 0);
            return { DI_SUCCESS };
        case 0xA4:   // report key: rejected by retail drives (used as a hardware check)
            s_lastError = 0x00052000;
            return { DI_DRIVE_ERROR };
        case 0xAB:   // seek
            return { DI_SUCCESS };
        case 0xD0: case 0xD1: case 0xDA:
            return { DI_DRIVE_ERROR };
        case 0xDB:   // request disc status
        case 0xDC:   // request retry number
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, 0);
            return { DI_SUCCESS };
        case 0xE0:   // request error
            if (r.outSize >= 4) Write32(0x80000000 | r.outAddr, s_lastError);
            s_lastError = 0;
            return { DI_SUCCESS };
        case 0xE3:   // stop motor
            return { DI_SUCCESS };
        case 0xE4:   // audio buffer config
            return { DI_SUCCESS };
        default:
            LOG_WARN("DI: unhandled ioctl command {:02x}", cmd);
            return { DI_SUCCESS };
        }
    }

    IOSReply Ioctlv(const IOSRequest& r) override
    {
        uint32_t cmd = r.in.empty() ? 0 : Read32(0x80000000 | r.in[0].addr) >> 24;
        LOG_INFO("DI ioctlv {:02x}", cmd);
        switch (cmd)
        {
        case 0x8B:   // open partition: out[0] = TMD, out[1] = error code
        {
            s_partitionOpen = true;
            std::vector<uint8_t> tmd;
            FILE* f = nullptr;
            std::string p = Disc_DataDir() + "/tmd.bin";
            if (!fopen_s(&f, p.c_str(), "rb") && f)
            {
                fseek(f, 0, SEEK_END);
                tmd.resize(ftell(f));
                fseek(f, 0, SEEK_SET);
                fread(tmd.data(), 1, tmd.size(), f);
                fclose(f);
            }
            if (!r.io.empty())
                memcpy(PhysPtr(r.io[0].addr), tmd.data(), std::min<size_t>(tmd.size(), r.io[0].size));
            if (r.io.size() > 1 && r.io[1].size >= 4)
                Write32(0x80000000 | r.io[1].addr, 0);
            return { DI_SUCCESS };
        }
        default:
            LOG_WARN("DI: unhandled ioctlv command {:02x}", cmd);
            return { DI_BAD_ARGUMENT };
        }
    }
};

std::shared_ptr<IOSDevice> MakeDIDevice() { return std::make_shared<DIDevice>(); }
