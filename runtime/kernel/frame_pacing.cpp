// Corrections for the 60 and 120 fps options (config frame_rate). main.cpp decreases the target
// time of the frame limiter. Most of the game uses real time, but some code advances one step for
// each frame. These overrides keep the 30 fps speed of that code. At 30 fps they do nothing.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/input.h"
#include "../hw/hw.h"
#include "../cpu/cpu.h"

#include <bit>
#include <cstdlib>

extern "C" uint32_t g_cfgFrameRate;   // 30, 60 or 120 (cpu/cpu.cpp, set in main.cpp)
bool FadeTrace_Enabled();             // kernel/fade_trace.cpp
void FadeTrace_Fade(const char* what, const PPCContext& c);

// How many frames now pass in one 30 fps frame: 1, 2 (60 fps) or 4 (120 fps). 1 at any rate
// with BKR_NO_60FPS_PACING=1 (a test switch that brings back the unpaced timing).
uint32_t FramePacing_Factor()
{
    static const bool off = [] { const char* e = std::getenv("BKR_NO_60FPS_PACING"); return e && *e && *e != '0'; }();
    return off || g_cfgFrameRate < 60 ? 1 : g_cfgFrameRate / 30;
}

// Screen fades (GameManager_StartFadeTo/From: r7 = length, r8 = delay before it starts) move
// one step per frame, so at 60 fps they took half the time. Multiplying both keeps every fade as
// long as on a Wii, and keeps the code that waits for a fade (the world change) at its
// console pace.
static void PaceFadeArgs(PPCContext& c)
{
    const uint32_t f = FramePacing_Factor();
    c.r[7] *= f;
    c.r[8] *= f;
}

PPC_OVERRIDE(GameManager_StartFadeTo)
{
    PaceFadeArgs(ctx);
    if (FadeTrace_Enabled()) FadeTrace_Fade("to", ctx);
    PPC_ORIGINAL(GameManager_StartFadeTo);
}

PPC_OVERRIDE(GameManager_StartFadeFrom)
{
    PaceFadeArgs(ctx);
    if (FadeTrace_Enabled()) FadeTrace_Fade("from", ctx);
    PPC_ORIGINAL(GameManager_StartFadeFrom);
}

// The world-change process is also paced: kernel/world_change.cpp.

// 120 fps. The frame queue of the game holds two frames. The game returns a drawn frame to the
// queue only at the video retrace, after the video interface shows its XFB. Thus a 60 Hz video
// signal limits the game to 60 fps.
//
// hw/vi.cpp raises an additional retrace interrupt when a frame is drawn and its copy is counted.
// The interval from the last returned frame is at least 1/120 s. This also limits the menus to 120
// fps. A retrace that finds no completed frame does not start a new interval. If it did, a frame
// that is slightly late would wait 8 ms more.
//
// This applies only while the callbacks of the frame queue are installed. The movie player
// installs its own post-retrace callback and counts retraces to time the movie. No other code
// counts retraces, except OSFatal. The program shows the picture from the XFB copy
// (gx/renderer.cpp), not from the video interface.
static uint64_t s_lastGivenBack = 0;   // timebase

PPC_OVERRIDE(Frame_PostRetraceCallback)
{
    const uint32_t waits = GameAddr(GA::FrameWaitsForRetrace);
    const bool waited = Read8(waits) != 0;
    PPC_ORIGINAL(Frame_PostRetraceCallback);
    if (waited && Read8(waits) == 0) s_lastGivenBack = Timebase_Now();
}

static void RequestRetraceIfReady()
{
    if (g_cfgFrameRate < 120 || Read8(GameAddr(GA::FrameWaitsForRetrace)) == 0 || Read32(GameAddr(GA::FrameCopiesPending)) == 0)
        return;
    if (Read32(GameAddr(GA::VIPreRetraceCallback)) != GameAddr(GA::Frame_PreRetraceCallback) ||
        Read32(GameAddr(GA::VIPostRetraceCallback)) != GameAddr(GA::Frame_PostRetraceCallback))
        return;
    VI_RequestRetrace(s_lastGivenBack + TB_FREQ / g_cfgFrameRate);
}

PPC_OVERRIDE(Frame_DrawDoneCallback)
{
    PPC_ORIGINAL(Frame_DrawDoneCallback);
    RequestRetraceIfReady();
}

PPC_OVERRIDE(Frame_DrawSyncCallback)
{
    PPC_ORIGINAL(Frame_DrawSyncCallback);
    RequestRetraceIfReady();
}

// The talk box shows its text one step for each frame (TextTyping_Tick). Without a correction, the
// text appears at double speed at 60 fps, and cutscene text that continues automatically goes away
// too early. The step divided by the factor gives the speed of the Wii.
PPC_OVERRIDE(TextTyping_Tick)
{
    const uint32_t f = FramePacing_Factor();
    if (f == 1)
    {
        PPC_ORIGINAL(TextTyping_Tick);
        return;
    }
    const uint32_t step = ctx.r[3] + 0x28;
    const uint32_t full = Read32(step);
    Write32(step, std::bit_cast<uint32_t>(std::bit_cast<float>(full) / (float)f));
    PPC_ORIGINAL(TextTyping_Tick);
    Write32(step, full);
}
