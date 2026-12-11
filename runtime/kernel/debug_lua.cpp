// Lua chunks that the runtime runs in the game. The retail game has no Lua parser ("parser not
// loaded"), so each chunk is Lua 5.1 bytecode from tools/luamini.py:
// - debug chunks for test runs, from the control port (input/control.cpp, "luab <hex>")
// - the chunks of the runtime (runtime/lua/, embedded through runtime/lua/chunks.inc), for
//   example for the travel option (kernel/travel.cpp). They report through error().
// The PackageLoadManager_Update override runs on the game thread one time for each frame, outside
// of all Lua calls. It runs one chunk from the queue with ScriptMan_RunChunk (luaL_loadbuffer and
// lua_pcall). If a debug chunk fails, the log shows the error. If the queue is empty, the cost is
// one check.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/text_entry.h"
#include "travel.h"

void Enhancements_GameTick(PPCContext& ctx, uint8_t* base);   // kernel/enhancements.cpp
void Fov_GameTick(PPCContext& ctx, uint8_t* base);            // kernel/fov.cpp
void Ultrawide_GameTick(PPCContext& ctx, uint8_t* base);      // kernel/ultrawide.cpp
bool Fov_OnLuaMessage(const std::string& msg);                // kernel/fov.cpp

#include <cstring>
#include <deque>
#include <mutex>
#include <string>

namespace
{
struct Queued
{
    std::string code;
    bool quiet;   // the runtime's own chunk: no log line for each run
};
std::mutex s_mutex;
std::deque<Queued> s_queue;
}

void DebugLua_Queue(const std::string& code)
{
    std::lock_guard lk(s_mutex);
    s_queue.push_back({ code, false });
}

void DebugLua_QueueQuiet(const std::string& code)
{
    std::lock_guard lk(s_mutex);
    s_queue.push_back({ code, true });
}

PPC_OVERRIDE(PackageLoadManager_Update)
{
    PPC_ORIGINAL(PackageLoadManager_Update);
    // the same safe point serves typing into the game's keyboard, changed Enhancements, the field of
    // view, ultrawide and travel
    TextEntry_GameTick(ctx, base);
    Enhancements_GameTick(ctx, base);
    Fov_GameTick(ctx, base);
    Ultrawide_GameTick(ctx, base);
    Travel_GameTick();
    Queued q;
    {
        std::lock_guard lk(s_mutex);
        if (s_queue.empty()) return;
        q = std::move(s_queue.front());
        s_queue.pop_front();
    }
    const std::string& code = q.code;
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
    if (!q.quiet) LOG_INFO("debug lua: {} ({} bytes)", ok ? "ok" : "FAILED", code.size());
}

// The message handler of the lua_pcall in ScriptMan_RunChunk. The original only converts the error
// to a string. This override also writes it to the log, so that each chunk that fails shows the
// reason. Debug chunks can report values with error(). The runtime reads the reports of its own
// chunks and does not log them.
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
        if (!Travel_OnLuaMessage(msg) && !Fov_OnLuaMessage(msg)) LOG_WARN("lua error: {}", msg);
    }
    else
        LOG_WARN("lua error: (error object is not a string)");
    ctx.r[3] = 0;
}
