// The StartupConfig store of the game. BootConfig_Init fills it with fixed defaults. The scripts
// also read keys that the retail game does not set, for example LeadSkipMode, EnableAllPortals,
// DisableTutorial and UnlockEverything. They read the store each time
// (GameManager:GetConfigValueAsBool and AsString), so a new value applies immediately.
// - StartupConfig_Set calls Config_Set of the game. kernel/enhancements.cpp uses it for the
//   Enhancements settings.
// - For tests, the environment variable BKR_STARTUP="Key=value;Key=value" sets keys after
//   BootConfig_Init. These values replace the values of the Enhancements settings.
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
    // The strings are in a scratch area below the stack pointer of the caller. The called function
    // saves LR at sp+4, so the strings start at sp+64.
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
