// Field of view (settings > Video > Field of view): widens the camera of the game during play.
//
// Camera data. A camera object contains 2*tan(fov/2) at +0xC, the same value divided by the aspect
// at +0x10, and the angle at +0x14. The angle is 45 degrees during play. It applies to the width
// of a 3:2 film frame, and the picture keeps the height of that frame. Thus the angle sets the
// vertical extent, and a wider aspect shows more at the sides (kernel/ultrawide.cpp).
//
// Camera_SetFovDegrees sets these values. The game calls it when a camera becomes active, and
// while the camera controller changes to a new angle. It does not call it for each frame.
//
// Only the main camera (g_CameraController +0x8) changes. The game uses this camera to draw, to
// cull and to aim the pointer. Thus the game draws the objects at the new edges, and the pointer
// stays correct. Other cameras, for example for the 3D icons of the menus, keep their values.
//
// Cutscenes keep the angle of the game. All cutscenes and the flights between islands use the
// cutscene director (Job_CutsceneController). runtime/lua/fov.lua wraps the start and the end of
// the director. The wrapper calls CameraController:SetFixedCamera with a marker string. The
// override removes the marker before the game sees it. The runtime installs the wrapper again when
// the script of the director loads into a new Lua state.
//
// The setting is a percentage of the angle of the game, so a camera that zooms continues to zoom.
// When the setting changes, or when a cutscene starts or ends, the game tick sets the main camera
// again from the last angle of the game.
#include "memory.h"
#include "../config.h"
#include "../game_addrs.h"
#include "../log.h"
#include "../lua/chunks.inc"

#include <algorithm>
#include <string>
#include <string_view>

void DebugLua_QueueQuiet(const std::string& code);   // kernel/debug_lua.cpp

namespace
{
constexpr double kMaxDegrees = 150.0;

// game thread only
uint32_t s_cam = 0;        // the main camera the game last set
double s_gameDeg = 0;      // the angle it gave it
int s_applied = 100;       // the percentage that camera has now
bool s_cutscene = false;   // a cutscene is playing
int s_install = 0;         // frames until the next try at installing the wrapper, 0 = installed
int s_tries = 0;

uint32_t MainCamera()
{
    uint32_t cc = Read32(GameAddr(GA::g_CameraController));
    return cc ? Read32(cc + 8) : 0;
}

// the percentage the main camera should have now
int Wanted() { return s_cutscene ? 100 : std::clamp(g_config.fovPercent, 75, 150); }

double Widened(double deg, int percent) { return std::min(deg * percent / 100.0, kMaxDegrees); }
}

PPC_OVERRIDE(Camera_SetFovDegrees)
{
    const uint32_t cam = ctx.r[3];
    if (cam && cam == MainCamera())
    {
        const int percent = Wanted();
        s_cam = cam;
        s_gameDeg = ctx.f[1].f64;
        s_applied = percent;
        if (percent != 100) ctx.f[1].f64 = Widened(s_gameDeg, percent);
    }
    PPC_ORIGINAL(Camera_SetFovDegrees);
}

// CameraController:SetFixedCamera(position, ...): the game passes a position table, which has no
// string form; fov.lua passes a marker string
PPC_OVERRIDE(Lua_SetFixedCamera)
{
    const uint32_t L = ctx.r[3];
    PPCContext saved = ctx;
    ctx.r[3] = L;
    ctx.r[4] = 2;   // the first argument after the controller
    ctx.r[5] = 0;
    PPC_CALL_INDIRECT(GameAddr(GA::lua_tolstring));
    const uint32_t str = ctx.r[3];
    ctx = saved;
    if (str)
    {
        const std::string_view arg((const char*)GuestPtr(str));
        if (arg == "BKR_FOV_CUTSCENE_ON" || arg == "BKR_FOV_CUTSCENE_OFF")
        {
            const bool on = arg == "BKR_FOV_CUTSCENE_ON";
            if (on != s_cutscene && g_config.fovPercent != 100)
                LOG_INFO("field of view: {}", on ? "a cutscene, the game's own" : "back in play");
            s_cutscene = on;
            ctx.r[3] = 0;   // no results
            return;
        }
    }
    PPC_ORIGINAL(Lua_SetFixedCamera);
}

// game thread, every script chunk the game loads (kernel/enhancements.cpp): the cutscene
// director's own script defines the class again, without the wrapper
void Fov_OnChunkLoad(std::string_view chunk)
{
    // string constants of a compiled chunk: 4-byte big-endian length with the NUL, the text, NUL
    auto lua = [](std::string_view s) {
        const uint32_t n = (uint32_t)s.size() + 1;
        std::string out{ (char)(n >> 24), (char)(n >> 16), (char)(n >> 8), (char)n };
        out += s;
        out.push_back('\0');
        return out;
    };
    static const std::string kClass = lua("Job_CutsceneController"), kStartup = lua("CutsceneStartup"),
                             kWait = lua("WaitForOtherCutscenes");
    if (chunk.find(kClass) == std::string_view::npos || chunk.find(kStartup) == std::string_view::npos ||
        chunk.find(kWait) == std::string_view::npos)
        return;
    s_cutscene = false;
    s_install = 1;
    s_tries = 0;
}

// a cutscene is playing (kernel/ultrawide.cpp keeps its 16:9 picture; game thread)
bool Fov_InCutscene() { return s_cutscene; }

// a report of fov.lua (kernel/debug_lua.cpp)
bool Fov_OnLuaMessage(const std::string& msg)
{
    if (msg.find("BKR_FOV ") == std::string::npos) return false;
    if (msg.find("BKR_FOV ok") != std::string::npos)
    {
        if (s_install) LOG_INFO("field of view: cutscenes keep their framing");
        s_install = 0;
    }
    else if (msg.find("BKR_FOV wait") == std::string::npos)
        LOG_WARN("field of view: {}", msg);
    return true;
}

// game thread, once per frame outside any game call (kernel/debug_lua.cpp)
void Fov_GameTick(PPCContext& ctx, uint8_t* base)
{
    // the wrapper, a frame after the director's script has run (and again each second until it
    // reports, at most a minute)
    if (s_install && --s_install == 0)
    {
        if (++s_tries <= 60)
        {
            DebugLua_QueueQuiet(std::string((const char*)kLuaFov, sizeof(kLuaFov)));
            s_install = 30;
        }
        else
            LOG_WARN("field of view: the cutscene wrapper did not install; cutscenes widen too");
    }
    const int percent = Wanted();
    if (percent == s_applied || !s_cam || s_cam != MainCamera()) return;
    // the game's own angle again, which the override widens or not
    PPCContext saved = ctx;
    ctx.r[3] = s_cam;
    ctx.f[1].f64 = s_gameDeg;
    PPC_CALL_INDIRECT(GameAddr(GA::Camera_SetFovDegrees));
    ctx = saved;
    LOG_INFO("field of view: {}% ({:.1f} degrees, the game's {:.1f}){}", percent, Widened(s_gameDeg, percent), s_gameDeg,
             s_cutscene ? " for a cutscene" : "");
}
