// Debug Lua for test runs: the live control port (input/control.cpp) takes "luab <hex>", a
// Lua 5.1 chunk compiled by tools/luamini.py (the retail build has the text parser stripped:
// "parser not loaded"), and queues it here. The PackageLoadManager_Update override (App_Run,
// once per frame, on the game thread and outside any Lua call) runs it with the game's own
// ScriptMan_RunChunk (luaL_loadbuffer + lua_pcall). A failing chunk is logged and dropped.
// Nothing is queued unless --control is given, so a normal run only pays one empty check
// per frame.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/text_entry.h"

void Enhancements_GameTick(PPCContext& ctx, uint8_t* base);   // kernel/enhancements.cpp

#include <cstring>
#include <deque>
#include <mutex>
#include <string>

namespace
{
std::mutex s_mutex;
std::deque<std::string> s_queue;
}

void DebugLua_Queue(const std::string& code)
{
    std::lock_guard lk(s_mutex);
    s_queue.push_back(code);
}

PPC_OVERRIDE(PackageLoadManager_Update)
{
    PPC_ORIGINAL(PackageLoadManager_Update);
    // the same safe point serves typing into the game's keyboard and changed Enhancements
    TextEntry_GameTick(ctx, base);
    Enhancements_GameTick(ctx, base);
    std::string code;
    {
        std::lock_guard lk(s_mutex);
        if (s_queue.empty()) return;
        code = std::move(s_queue.front());
        s_queue.pop_front();
    }
    uint32_t sm = Read32(GameAddr(GA::g_ScriptMan));
    constexpr uint32_t kScratch = 4096;
    static const char kName[] = "=debug";
    if (!sm || code.size() + sizeof(kName) + 64 > kScratch)
    {
        LOG_WARN("debug lua: dropped ({})", sm ? "too long" : "no script manager yet");
        return;
    }
    PPCContext saved = ctx;
    // chunk text and name in a scratch area below the caller's stack pointer; the callee's
    // frames start under it
    uint32_t sp = (saved.r[1] - kScratch) & ~15u;
    uint32_t nameAddr = sp + 64;
    uint32_t codeAddr = nameAddr + sizeof(kName);
    memcpy(GuestPtr(nameAddr), kName, sizeof(kName));
    memcpy(GuestPtr(codeAddr), code.data(), code.size());
    ctx.r[1] = sp;
    ctx.r[3] = sm;
    ctx.r[4] = codeAddr;
    ctx.r[5] = (uint32_t)code.size();
    ctx.r[6] = nameAddr;
    ctx.r[7] = 0;
    ctx.r[8] = 0;
    PPC_CALL_INDIRECT(GameAddr(GA::ScriptMan_RunChunk));
    bool ok = ctx.r[3] != 0;
    ctx = saved;
    LOG_INFO("debug lua: {} ({} bytes)", ok ? "ok" : "FAILED", code.size());
}

// The message handler of ScriptMan_RunChunk's lua_pcall: the original only converts the
// error to a string. The runtime also logs it, so failing debug chunks (and any failing
// script chunk the game runs this way) say why; debug chunks can report values with error().
PPC_OVERRIDE(ScriptMan_ErrorHandler)
{
    uint32_t L = ctx.r[3];
    PPCContext saved = ctx;
    ctx.r[3] = L;
    ctx.r[4] = 0xFFFFFFFFu;   // -1: the error object
    ctx.r[5] = 0;
    PPC_CALL_INDIRECT(GameAddr(GA::lua_tolstring));
    uint32_t str = ctx.r[3];
    ctx = saved;
    if (str)
    {
        std::string msg((const char*)GuestPtr(str));
        if (msg.size() > 2000) msg.resize(2000);
        LOG_WARN("lua error: {}", msg);
    }
    else
        LOG_WARN("lua error: (error object is not a string)");
    ctx.r[3] = 0;
}
