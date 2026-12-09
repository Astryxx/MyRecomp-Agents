// Fixes for the 60 fps option (config frame_rate = 60; main.cpp halves the frame limiter's
// target). Most of the game follows real time, but some code advances one step per frame and
// was only ever paced at 30 fps. These overrides keep such code at its 30 fps pace in real
// time; at 30 fps they do nothing.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/input.h"

#include <bit>
#include <cstdlib>

extern "C" uint32_t g_cfgFrameRate;   // 30 or 60 (cpu/cpu.cpp, set in main.cpp)
bool FadeTrace_Enabled();             // kernel/fade_trace.cpp
void FadeTrace_Fade(const char* what, const PPCContext& c);

// Screen fades (GameManager_StartFadeTo/From: r7 = length, r8 = delay before it starts) move
// one step per frame, so at 60 fps they took half the time. Doubling both keeps every fade as
// long as on a Wii, and keeps the code that waits for a fade (the world change) at its
// console pace.
// True at 60 fps unless BKR_NO_60FPS_PACING=1 (a test switch that brings back the old timing).
bool Fps60_Pacing()
{
    static const bool off = [] { const char* e = std::getenv("BKR_NO_60FPS_PACING"); return e && *e && *e != '0'; }();
    return g_cfgFrameRate == 60 && !off;
}

static void Fps60_FadeArgs(PPCContext& c)
{
    if (!Fps60_Pacing()) return;
    c.r[7] *= 2;
    c.r[8] *= 2;
}

PPC_OVERRIDE(GameManager_StartFadeTo)
{
    Fps60_FadeArgs(ctx);
    if (FadeTrace_Enabled()) FadeTrace_Fade("to", ctx);
    PPC_ORIGINAL(GameManager_StartFadeTo);
}

PPC_OVERRIDE(GameManager_StartFadeFrom)
{
    Fps60_FadeArgs(ctx);
    if (FadeTrace_Enabled()) FadeTrace_Fade("from", ctx);
    PPC_ORIGINAL(GameManager_StartFadeFrom);
}

// The world-change process is also paced for 60 fps: kernel/world_change.cpp.

// The talk box types its text one step per frame (TextTyping_Tick: shown characters += a
// per-frame amount), so at 60 fps every line typed out twice as fast and the self-advancing
// cutscene text (the typing plus a 2 s hold the Flash movie times in real time) moved on early.
// Half the step keeps the typing at its Wii speed.
PPC_OVERRIDE(TextTyping_Tick)
{
    if (!Fps60_Pacing())
    {
        PPC_ORIGINAL(TextTyping_Tick);
        return;
    }
    const uint32_t step = ctx.r[3] + 0x28;
    const uint32_t full = Read32(step);
    Write32(step, std::bit_cast<uint32_t>(std::bit_cast<float>(full) * 0.5f));
    PPC_ORIGINAL(TextTyping_Tick);
    Write32(step, full);
}
