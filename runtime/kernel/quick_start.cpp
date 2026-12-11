// Quick start (F1 > System > Start-up, [System] quick_start; off by default): the game gets to its
// main menu after 14 s instead of 70 s.
//
// The normal start shows the strap screen, the EA logo movie, the title screen and the intro
// comic. The strap screen waits for A for a maximum of 16 s. The title screen waits for A. The
// player cannot skip the intro comic.
//
// Quick start skips the EA logo and the intro comic. MoviePlayer_FileName shows which file a movie
// player opens, and MoviePlayer_PlayLoop returns immediately for these files. The game then closes
// the player as after the last frame. The runtime presses A for the strap screen and the title
// screen, and stops at the intro comic. Thus it does not select an item in the main menu. Other
// movies play normally.
#include "memory.h"
#include "../config.h"
#include "../log.h"
#include "../game_addrs.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <cstring>
#include <string>

std::atomic<bool> g_quickStartTaps{ false };   // input.cpp taps A while set

namespace
{
uint32_t s_skipPlayer = 0;   // the movie player whose file is a skipped movie
bool s_skipIsIntro = false;  // that movie is the intro (after the title screen)
uint64_t s_tapsUntil = 0;    // safety: the taps end after this many ms even without the intro
bool s_armed = false;

bool Skipped(const char* name)
{
    return strncmp(name, "ealogo_", 7) == 0 || strncmp(name, "intro_", 6) == 0;
}
}   // namespace

void QuickStart_Init()
{
    if (!g_config.quickStart || getenv("BKR_NO_QUICK_START")) return;
    s_armed = true;
    s_tapsUntil = SDL_GetTicks() + 45000;
    g_quickStartTaps = true;
    LOG_INFO("quick start: skipping the logo and intro movies");
}

bool QuickStart_TapsActive()
{
    if (g_quickStartTaps && SDL_GetTicks() > s_tapsUntil) g_quickStartTaps = false;
    return g_quickStartTaps;
}

PPC_OVERRIDE(MoviePlayer_FileName)
{
    uint32_t player = ctx.r[3];
    PPC_ORIGINAL(MoviePlayer_FileName);
    if (!s_armed || !ctx.r[3]) return;
    char name[64] = {};
    for (int i = 0; i < 63; i++)
        if (!(name[i] = (char)Read8(ctx.r[3] + i))) break;
    if (Skipped(name))
    {
        s_skipPlayer = player;
        s_skipIsIntro = strncmp(name, "intro_", 6) == 0;
        LOG_INFO("quick start: skipping {}", name);
    }
    else if (s_skipPlayer == player)
        s_skipPlayer = 0;
}

PPC_OVERRIDE(MoviePlayer_PlayLoop)
{
    if (s_armed && s_skipPlayer && ctx.r[3] == s_skipPlayer)
    {
        s_skipPlayer = 0;
        // the intro follows the title screen: the boot is past everything that waits for A
        if (s_skipIsIntro && g_quickStartTaps.exchange(false)) LOG_INFO("quick start: taps off");
        return;
    }
    PPC_ORIGINAL(MoviePlayer_PlayLoop);
}
