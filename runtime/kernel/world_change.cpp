// The world-change process (WorldChange_Update: 24 steps, one per frame unless a step waits;
// the step is at +0x10) and the Flash screens it waits for (step 22 waits until the UI engine
// reports no screen loaded, UIEngine "AreAnyScreensLoaded").
//
// On the new-game route the backstory cutscene's job fades out its three comic slides one
// after another (about 22 fields each) while the world change unloads the old world, and with
// it that job, at step 21. On a Wii (30 fps) the last fade-out starts 8 fields before that.
// At 60 fps the steps (and the fades they wait for, kernel/fps60.cpp) came twice as fast, the
// job died before it reached the first slide, the slide stayed loaded and the screen stayed
// black before Create-a-Sim. Two fixes:
//  - at 60 fps the process is updated on every other frame, which restores the console's
//    order of events;
//  - as a safety net at any frame rate, when step 22 has waited about 5 s and the only screens
//    still loaded are slides (UISlideShow*, whose owner can no longer close them), they are
//    unloaded. A Wii with the same timing would stay black; this only ends that wait.
// BKR_FADE_TRACE=1 also logs each step and each screen load and unload.
#include "memory.h"
#include "../log.h"
#include "../game_addrs.h"
#include "../input/input.h"

#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

bool Fps60_Pacing();                  // kernel/fps60.cpp
bool FadeTrace_Enabled();             // kernel/fade_trace.cpp
std::string FadeTrace_GuestString(uint32_t a);

namespace
{
constexpr uint32_t kStepWaitScreens = 22;
constexpr int kStuckUpdates = 150;   // process updates (30 a second) at that step before the net acts

std::mutex s_mutex;
std::map<std::string, std::string> s_screens;   // loaded screens: tag -> swf name

std::vector<std::string> LoadedScreens()
{
    std::lock_guard lk(s_mutex);
    std::vector<std::string> out;
    for (auto& [tag, swf] : s_screens) out.push_back(tag);
    return out;
}

// Asks the game to unload a screen, as UIBase:Cleanup would (the tag goes in a scratch area
// below the caller's stack pointer; the callee's frames start under it).
void UnloadScreen(PPCContext& ctx, uint8_t* base, const std::string& tag)
{
    uint32_t ui = Read32(GameAddr(GA::g_UIEngine));
    if (!ui || tag.size() > 200) return;
    PPCContext saved = ctx;
    uint32_t sp = (saved.r[1] - 512) & ~15u;
    uint32_t tagAddr = sp + 64;
    memcpy(GuestPtr(tagAddr), tag.c_str(), tag.size() + 1);
    ctx.r[1] = sp;
    ctx.r[3] = ui;
    ctx.r[4] = tagAddr;
    PPC_CALL_INDIRECT(GameAddr(GA::UIEngine_UnloadScreen));
    ctx = saved;
}

void SafetyNet(PPCContext& ctx, uint8_t* base, uint32_t step)
{
    static int s_waited = 0;
    static bool s_reported = false;
    if (step != kStepWaitScreens)
    {
        s_waited = 0;
        s_reported = false;
        return;
    }
    if (++s_waited < kStuckUpdates) return;
    std::vector<std::string> loaded = LoadedScreens();
    bool onlySlides = !loaded.empty();
    std::string list;
    for (auto& t : loaded)
    {
        onlySlides = onlySlides && t.rfind("UISlideShow", 0) == 0;
        list += (list.empty() ? "" : ", ") + t;
    }
    if (onlySlides)
    {
        LOG_WARN("world change: waited {} updates for orphaned slides ({}); unloading them", s_waited, list);
        for (auto& t : loaded) UnloadScreen(ctx, base, t);
        s_waited = 0;
    }
    else if (!s_reported)
    {
        LOG_WARN("world change: waited {} updates for screens to unload ({})", s_waited, list.empty() ? "none known" : list);
        s_reported = true;
    }
}
}

// For the control port's "screens" command: "tag=swf, ..." or "none".
std::string WorldChange_LoadedScreensText()
{
    std::lock_guard lk(s_mutex);
    std::string out;
    for (auto& [tag, swf] : s_screens) out += (out.empty() ? "" : ", ") + tag + "=" + swf;
    return out.empty() ? "none" : out;
}

// The tag of a loaded screen that shows this swf, or "" (input/text_entry.cpp).
std::string WorldChange_ScreenTagOf(const std::string& swf)
{
    std::lock_guard lk(s_mutex);
    for (auto& [tag, name] : s_screens)
        if (name == swf) return tag;
    return {};
}

PPC_OVERRIDE(WorldChange_Update)
{
    static bool s_skip = false;
    if (Fps60_Pacing())
    {
        s_skip = !s_skip;
        if (s_skip) return;
    }
    uint32_t proc = ctx.r[3];
    uint32_t before = Read32(proc + 0x10);
    PPC_ORIGINAL(WorldChange_Update);
    uint32_t after = Read32(proc + 0x10);
    if (after != before && FadeTrace_Enabled())
        LOG_INFO("world change {:08x}: step {} -> {} at field {}", proc, before, after, Input_Field());
    SafetyNet(ctx, base, after);
}

PPC_OVERRIDE(UIEngine_LoadScreen)
{
    std::string tag = FadeTrace_GuestString(ctx.r[4]), swf = FadeTrace_GuestString(ctx.r[5]);
    if (FadeTrace_Enabled()) LOG_INFO("screen: load {} ({}) at field {}", tag, swf, Input_Field());
    {
        std::lock_guard lk(s_mutex);
        s_screens[tag] = swf;
    }
    PPC_ORIGINAL(UIEngine_LoadScreen);
}

PPC_OVERRIDE(UIEngine_UnloadScreen)
{
    std::string tag = FadeTrace_GuestString(ctx.r[4]);
    if (FadeTrace_Enabled()) LOG_INFO("screen: unload {} at field {}", tag, Input_Field());
    {
        std::lock_guard lk(s_mutex);
        s_screens.erase(tag);
    }
    PPC_ORIGINAL(UIEngine_UnloadScreen);
}
