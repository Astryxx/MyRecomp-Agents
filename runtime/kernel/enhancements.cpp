// Enhancements (settings > Enhancements): changes to the game itself, off by default.
//
// Unlock everything: the game's own debug switch StartupConfig.UnlockEverything (no retail
// default). The scripts read it in two places: the arcade machine (UIArcadeMachine.lua)
// lists every lockpicking, forensics and hacking puzzle instead of the player's unlocked ones,
// and the build-mode inventory (UIConstructionInventory.lua, 5 checks) offers every item.
//
// Unlock all arcade minigames: the arcade alone. The scripts are Lua 5.1 bytecode with the
// strings stored as constants, so as the arcade's chunk loads (luaL_loadbuffer) its one
// "UnlockEverything" constant is renamed to "UnlockArcadeGame" (same length, so nothing else in
// the chunk moves). The chunk is found by content (its source name is stripped): the only one
// with both that constant and a "UIArcadeMachine" constant, the same in all three releases.
// The arcade then reads UnlockArcadeGame, which is set when either setting is on, so the arcade
// keeps following "Unlock everything" too.
//
// Both keys are set right after BootConfig_Init and again whenever a setting changes (on the game
// thread, between frames); the scripts read them each time the arcade or the inventory opens.
#include "memory.h"
#include "../config.h"
#include "../game_addrs.h"
#include "../log.h"

#include <cstring>
#include <string>
#include <string_view>

bool StartupConfig_Set(PPCContext& ctx, uint8_t* base, const std::string& key, const std::string& value);   // kernel/startup_config.cpp

namespace
{
constexpr char kGameKey[] = "UnlockEverything";
constexpr char kArcadeKey[] = "UnlockArcadeGame";
static_assert(sizeof(kGameKey) == sizeof(kArcadeKey), "the renamed constant must keep its length");

// Lua 5.1 string constants on the Wii: a 4-byte big-endian length that counts the NUL, the text,
// the NUL.
std::string LuaConst(const char* s)
{
    uint32_t n = (uint32_t)std::strlen(s) + 1;
    std::string out{ (char)(n >> 24), (char)(n >> 16), (char)(n >> 8), (char)n };
    out.append(s, n);   // includes the NUL
    return out;
}

bool s_applied = false;
bool s_arcade = false, s_everything = false;   // what the game's store holds

void Apply(PPCContext& ctx, uint8_t* base)
{
    const bool arcade = g_config.unlockArcade, everything = g_config.unlockEverything;
    if (s_applied && arcade == s_arcade && everything == s_everything) return;
    bool ok = StartupConfig_Set(ctx, base, kGameKey, everything ? "true" : "false") &&
              StartupConfig_Set(ctx, base, kArcadeKey, arcade || everything ? "true" : "false");
    if (!ok) return;   // no store yet
    if (s_applied || arcade || everything)
        LOG_INFO("enhancements: unlock all arcade minigames {}, unlock everything {}", arcade ? "on" : "off",
                 everything ? "on" : "off");
    s_applied = true;
    s_arcade = arcade;
    s_everything = everything;
}
}

void Enhancements_OnBootConfig(PPCContext& ctx, uint8_t* base) { Apply(ctx, base); }

// game thread, once per frame outside any Lua call (kernel/debug_lua.cpp)
void Enhancements_GameTick(PPCContext& ctx, uint8_t* base) { Apply(ctx, base); }

PPC_OVERRIDE(luaL_loadbuffer)
{
    static const std::string kFrom = LuaConst(kGameKey), kTo = LuaConst(kArcadeKey), kArcade = LuaConst("UIArcadeMachine");
    const uint32_t buf = ctx.r[4], size = ctx.r[5];
    if (buf && size >= 12 && size < 0x1000000 && !std::memcmp(GuestPtr(buf), "\x1bLuaQ", 5))
    {
        std::string_view chunk((const char*)GuestPtr(buf), size);
        size_t at = chunk.find(kFrom);
        if (at != std::string_view::npos && chunk.find(kArcade) != std::string_view::npos)
        {
            int renamed = 0;
            for (; at != std::string_view::npos; at = chunk.find(kFrom, at + kFrom.size()), renamed++)
                std::memcpy(GuestPtr(buf + (uint32_t)at), kTo.data(), kTo.size());
            LOG_INFO("enhancements: arcade script reads {} ({} constant)", kArcadeKey, renamed);
        }
    }
    PPC_ORIGINAL(luaL_loadbuffer);
}
