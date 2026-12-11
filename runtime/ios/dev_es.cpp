// /dev/es : ticket/title services (only what a disc title needs)
#include "ios.h"
#include "../kernel/host.h"
#include "disc.h"
#include "../kernel/memory.h"
#include "../log.h"
#include "../region.h"
#include "../hw/hw.h"
#include "../kernel/scheduler.h"
#include "../game_addrs.h"

#include <atomic>
#include <chrono>
#include <vector>
#ifdef __ANDROID__
#include "../ui/i18n.h"
#include <SDL3/SDL.h>
extern bool g_noMessageBox;   // log.cpp
#endif

// The game returns to the console. "Wii Menu" in the HOME menu (ES_LaunchTitle) and power off
// close the program. "Reset" (STM hot reset) restarts it. Android: an app cannot start itself
// again (Host_CanRestart), so a reset closes the app after a message.
[[noreturn]] static void LeaveGame(bool restart)
{
#ifdef __ANDROID__
    if (restart)
    {
        // This runs on the game thread, a fiber: Host_ShowSimpleMessageBox shows the box from a plain
        // thread. The game has already shut its devices down, so it cannot continue.
        LOG_INFO("game requested reset: Android cannot restart the app; asking the player to open it again");
        { void Input_StopRumble(); Input_StopRumble(); }
        if (!g_noMessageBox)
            Host_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "MyRecomp - Agents",
                                      TR("The game was reset. The app closes now: open it again to play."));
        fflush(nullptr);
        _Exit(0);
    }
#endif
    LOG_INFO("{}", restart ? "game requested reset: restarting" : "game requested exit");
    if (restart) Host_Restart(nullptr);
    { void Input_StopRumble(); Input_StopRumble(); }
    fflush(nullptr);
    _Exit(0);
}

// OSRestart (the Reset button) in a disc game boots the disc again: __OSReboot ->
// __OSBootDol, the apploader, then main.dol from the start. The recompiled executable cannot
// reload itself in place, so it restarts, as for the STM hot reset. The game's shutdown
// functions (__OSShutdownDevices) have already run.
PPC_OVERRIDE(__OSReboot)
{
    LOG_INFO("OSRestart: rebooting the disc (code {})", ctx.r[3]);
    LeaveGame(true);
}


static std::vector<uint8_t> LoadFile(const std::string& p)
{
    std::vector<uint8_t> v;
    FILE* f = nullptr;
    if (!fopen_s(&f, p.c_str(), "rb") && f)
    {
        fseek(f, 0, SEEK_END);
        v.resize(ftell(f));
        fseek(f, 0, SEEK_SET);
        fread(v.data(), 1, v.size(), f);
        fclose(f);
    }
    return v;
}

class ESDevice : public IOSDevice
{
public:
    ESDevice() : IOSDevice("/dev/es") {}

    IOSReply Ioctlv(const IOSRequest& r) override
    {
        auto out32 = [&](size_t i, uint32_t v) { if (r.io.size() > i && r.io[i].size >= 4) Write32(0x80000000 | r.io[i].addr, v); };
        auto out64 = [&](size_t i, uint64_t v) { if (r.io.size() > i && r.io[i].size >= 8) Write64(0x80000000 | r.io[i].addr, v); };
        switch (r.ioctl)
        {
        case 0x08:   // LaunchTitle (return to the Wii Menu)
            LeaveGame(false);
        case 0x07:   // GetDeviceID
            out32(0, 0x0403AC68);
            return { IPC_SUCCESS };
        case 0x20:   // GetTitleID
            out64(0, Region_Current().titleId);
            return { IPC_SUCCESS };
        case 0x1D:   // GetTitleDir
        {
            uint64_t tid = r.in.empty() ? Region_Current().titleId : Read64(0x80000000 | r.in[0].addr);
            char buf[32];
            snprintf(buf, sizeof(buf), "/title/%08x/%08x/data", (uint32_t)(tid >> 32), (uint32_t)tid);
            if (!r.io.empty())
                memcpy(PhysPtr(r.io[0].addr), buf, std::min<size_t>(strlen(buf) + 1, r.io[0].size));
            return { IPC_SUCCESS };
        }
        case 0x16:   // GetConsumption: no limits
            out32(1, 0);
            return { IPC_SUCCESS };
        case 0x12:   // GetTicketViewCount
            out32(0, 1);
            return { IPC_SUCCESS };
        case 0x13:   // GetTicketViews
        {
            if (!r.io.empty())
            {
                std::vector<uint8_t> tik = LoadFile(Disc_DataDir() + "/ticket.bin");
                uint8_t* o = PhysPtr(r.io[0].addr);
                memset(o, 0, r.io[0].size);
                // ticket view: view id(4) + ticket fields from 0x1D0
                if (tik.size() >= 0x2A4 && r.io[0].size >= 0xD8)
                    memcpy(o + 4, tik.data() + 0x1D0, 0xD4);
            }
            return { IPC_SUCCESS };
        }
        case 0x14:   // GetTMDViewCount
        {
            std::vector<uint8_t> tmd = LoadFile(Disc_DataDir() + "/tmd.bin");
            out32(0, (uint32_t)(0x5C + 2 + 0x10 * (tmd.size() >= 0x1E0 ? ((tmd[0x1DE] << 8) | tmd[0x1DF]) : 0)));
            return { IPC_SUCCESS };
        }
        case 0x1B:   // DIGetTicketView
        {
            if (!r.io.empty())
            {
                std::vector<uint8_t> tik = LoadFile(Disc_DataDir() + "/ticket.bin");
                uint8_t* o = PhysPtr(r.io[0].addr);
                memset(o, 0, r.io[0].size);
                if (tik.size() >= 0x2A4 && r.io[0].size >= 0xD8)
                    memcpy(o + 4, tik.data() + 0x1D0, 0xD4);
            }
            return { IPC_SUCCESS };
        }
        case 0x39:   // DIGetTMDSize
        {
            std::vector<uint8_t> tmd = LoadFile(Disc_DataDir() + "/tmd.bin");
            out32(0, (uint32_t)tmd.size());
            return { IPC_SUCCESS };
        }
        case 0x3A:   // DIGetTMD
        {
            std::vector<uint8_t> tmd = LoadFile(Disc_DataDir() + "/tmd.bin");
            if (!r.io.empty())
                memcpy(PhysPtr(r.io[0].addr), tmd.data(), std::min<size_t>(tmd.size(), r.io[0].size));
            return { IPC_SUCCESS };
        }
        case 0x1C:   // DIVerify
            return { IPC_SUCCESS };
        default:
            return IOSDevice::Ioctlv(r);
        }
    }
};

std::shared_ptr<IOSDevice> MakeESDevice() { return std::make_shared<ESDevice>(); }

// ------------------------------------------------------------------ STM
class STMImmediate : public IOSDevice
{
public:
    STMImmediate() : IOSDevice("/dev/stm/immediate") {}
    IOSReply Ioctl(const IOSRequest& r) override
    {
        switch (r.ioctl)
        {
        case 0x2001: case 0x2002: LeaveGame(true);    // hot reset
        case 0x2003: LeaveGame(false);                // shutdown
        case 0x3001: return { IPC_SUCCESS };   // get idle mode
        case 0x3002: return { IPC_SUCCESS };   // release event hook
        case 0x4001: return { IPC_SUCCESS };   // unk
        case 0x5001: return { IPC_SUCCESS };   // VI dimming
        case 0x6001: case 0x6002: return { IPC_SUCCESS };
        case 0x7001: return { IPC_SUCCESS };   // LED
        default: return { IPC_SUCCESS };
        }
    }
};

// The Reset button of the console. The SDK keeps an event hook ioctl (0x1000) open on
// /dev/stm/eventhook. A press completes it with event 0x20000 in the output buffer.
// __OSStateEventHandler then makes sure that the button is still down (PI INTSR bit 16 clear) and
// calls the reset callback of the game. The game resets the console with OSRestart and __OSReboot.
// The override of __OSReboot restarts the program.
namespace
{
std::atomic<bool> s_resetPress{ false };   // set by the input code, taken on the game thread
uint32_t s_hookAddr = 0, s_hookOut = 0;    // the pending event-hook request (game thread only)
bool s_resetDown = false;
std::chrono::steady_clock::time_point s_resetUp;

void STMPoll()
{
    auto now = std::chrono::steady_clock::now();
    if (s_resetPress.exchange(false))
    {
        if (!s_hookAddr)
            LOG_WARN("Reset pressed, but the game has no STM event hook pending: ignored");
        else
        {
            LOG_INFO("Reset button pressed");
            PI_SetInterrupt(INT_CAUSE_RST_BUTTON, false);   // held down (the bit reads 1 when released)
            s_resetDown = true;
            s_resetUp = now + std::chrono::milliseconds(500);
            if (s_hookOut) Write32(0x80000000 | s_hookOut, 0x20000);
            uint32_t addr = s_hookAddr;
            s_hookAddr = s_hookOut = 0;
            IOS_SendDelayedReply(addr, IPC_SUCCESS, 0);
        }
    }
    if (s_resetDown && now >= s_resetUp)
    {
        PI_SetInterrupt(INT_CAUSE_RST_BUTTON, true);   // released
        s_resetDown = false;
    }
}
}   // namespace

void Console_PressReset()
{
    s_resetPress = true;
    Sched_WakeIdle();
}

class STMEventHook : public IOSDevice
{
public:
    STMEventHook() : IOSDevice("/dev/stm/eventhook") {}
    IOSReply Ioctl(const IOSRequest& r) override
    {
        if (r.ioctl == 0x1000)
        {
            // Event hook: replied to only when the power/reset button is pressed.
            s_hookAddr = r.addr;
            s_hookOut = r.outSize >= 4 ? r.outAddr : 0;
            IOSReply rep;
            rep.pending = true;
            return rep;
        }
        return { IPC_SUCCESS };
    }
};

std::shared_ptr<IOSDevice> MakeSTMImmediate() { return std::make_shared<STMImmediate>(); }
std::shared_ptr<IOSDevice> MakeSTMEventHook()
{
    static bool hooked = false;
    if (!hooked) Sched_AddPollHook(STMPoll), hooked = true;
    return std::make_shared<STMEventHook>();
}
