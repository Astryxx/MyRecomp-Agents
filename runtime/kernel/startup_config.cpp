// The game's StartupConfig store: BootConfig_Init builds it from
// hardcoded defaults only, and the scripts also ask for keys that retail never sets
// (LeadSkipMode, EnableAllPortals, DisableTutorial, UnlockEverything...). Scripts read it with
// GameManager:GetConfigValueAsBool / AsString, every time, so a value set later counts from then.
//
// - StartupConfig_Set calls the game's own Config_Set; kernel/enhancements.cpp uses it for the
//   Enhancements settings, at boot and when they change.
// - Test harness: with BKR_STARTUP="Key=value;Key=value" in the environment, each pair is set
//   right after BootConfig_Init (after the Enhancements, so the harness wins). It is never set by
//   the launcher or the settings.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

void Enhancements_OnBootConfig(PPCContext& ctx, uint8_t* base);   // kernel/enhancements.cpp

namespace
{
std::atomic<uint32_t> s_store{ 0 };   // the store BootConfig_Init filled

std::vector<std::pair<std::string, std::string>> ParsePairs(const char* s)
{
    std::vector<std::pair<std::string, std::string>> out;
    std::string all(s);
    size_t pos = 0;
    while (pos <= all.size())
    {
        size_t end = all.find(';', pos);
        if (end == std::string::npos) end = all.size();
        std::string item = all.substr(pos, end - pos);
        size_t eq = item.find('=');
        if (eq != std::string::npos && eq > 0) out.emplace_back(item.substr(0, eq), item.substr(eq + 1));
        pos = end + 1;
    }
    return out;
}
}

// Sets StartupConfig.<key> = value with the game's Config_Set (game thread, outside Lua calls
// or inside the BootConfig_Init override). False before the store exists.
bool StartupConfig_Set(PPCContext& ctx, uint8_t* base, const std::string& key, const std::string& value)
{
    uint32_t store = s_store;
    uint32_t section = Read32(GameAddr(GA::StartupConfigSectionPtr));   // PTR_s_StartupConfig: "StartupConfig"
    if (!store || !section || key.size() + value.size() + 2 > 1024 - 64 - 16) return false;
    PPCContext saved = ctx;
    // the strings live in a scratch area below the caller's stack pointer; the callee's frame
    // starts under it (its LR save lands at sp+4, so the strings start at sp+64)
    uint32_t sp = (saved.r[1] - 1024) & ~15u;
    uint32_t keyAddr = sp + 64;
    uint32_t valAddr = keyAddr + (uint32_t)key.size() + 1;
    memcpy(GuestPtr(keyAddr), key.c_str(), key.size() + 1);
    memcpy(GuestPtr(valAddr), value.c_str(), value.size() + 1);
    ctx.r[1] = sp;
    ctx.r[3] = store;
    ctx.r[4] = section;
    ctx.r[5] = keyAddr;
    ctx.r[6] = valAddr;
    PPC_CALL_INDIRECT(GameAddr(GA::Config_Set));
    ctx = saved;
    return true;
}

PPC_OVERRIDE(BootConfig_Init)
{
    PPC_ORIGINAL(BootConfig_Init);
    s_store = ctx.r[3];
    Enhancements_OnBootConfig(ctx, base);
    const char* env = std::getenv("BKR_STARTUP");
    if (!env || !*env) return;
    for (auto& [key, value] : ParsePairs(env))
        if (StartupConfig_Set(ctx, base, key, value)) LOG_INFO("startup config: StartupConfig.{} = {}", key, value);
}
