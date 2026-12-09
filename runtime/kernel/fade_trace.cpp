// BKR_FADE_TRACE=1: logs every screen fade the game starts (GameManager_StartFadeTo/From),
// with the video field, colour, length in frames and the two callers above it, each step of
// the world-change process (kernel/fps60.cpp), whose end fades the screen back in, the Flash
// screens loaded and unloaded (kernel/world_change.cpp; a world change waits until none is
// loaded) and the ActionScript functions scripts call on them (UIEngineUtils:AptCallFunction). Test aid for
// fades that never end (a black screen where the game waits for something). Off by default:
// the overrides then only add one flag check per fade.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/input.h"

#include <cstdlib>
#include <string>

bool FadeTrace_Enabled()
{
    static const bool on = [] { const char* e = std::getenv("BKR_FADE_TRACE"); return e && *e && *e != '0'; }();
    return on;
}

// A NUL-terminated guest string (at most 64 characters), "?" for an address outside RAM.
std::string FadeTrace_GuestString(uint32_t a)
{
    std::string out;
    if (a < 0x80000000 || a >= 0x94000000) return "?";
    for (uint32_t i = 0; i < 64; i++)
    {
        char ch = (char)Read8(CanonAddr(a + i));
        if (!ch) break;
        out += ch;
    }
    return out;
}

void FadeTrace_Fade(const char* what, const PPCContext& c)
{
    // caller: lr at entry; its caller: the saved lr in the caller's frame (back chain at r1)
    uint32_t sp = c.r[1];
    uint32_t up = (sp >= 0x80000000 && sp < 0x94000000) ? Read32(Read32(sp) + 4) : 0;
    LOG_INFO("fade: {} rgb {:02x}{:02x}{:02x} frames {} delay {} at field {} (from {:08x} <- {:08x})", what,
             c.r[4] & 0xFF, c.r[5] & 0xFF, c.r[6] & 0xFF, c.r[7], c.r[8], Input_Field(), c.lr, up);
}

namespace
{
bool Enabled() { return FadeTrace_Enabled(); }
}

PPC_OVERRIDE(UIEngine_CallScreenFunction)
{
    if (Enabled())
        LOG_INFO("screen: call {} on {} at field {}", FadeTrace_GuestString(ctx.r[4]), ctx.r[6] ? FadeTrace_GuestString(ctx.r[6]) : "(none)",
                 Input_Field());
    PPC_ORIGINAL(UIEngine_CallScreenFunction);
}

// What the screens themselves report (their setVar calls): button presses, sounds, results.
PPC_OVERRIDE(UIEngine_SetVariable)
{
    if (Enabled())
        LOG_INFO("screen: {} sets {} = {} at field {}", ctx.r[4] ? FadeTrace_GuestString(ctx.r[4]) : "(none)",
                 ctx.r[5] ? FadeTrace_GuestString(ctx.r[5]) : "(none)", ctx.r[6] ? FadeTrace_GuestString(ctx.r[6]) : "(none)",
                 Input_Field());
    PPC_ORIGINAL(UIEngine_SetVariable);
}
