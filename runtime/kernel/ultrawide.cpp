// Ultrawide (settings > Video > Fill ultrawide screens): a window wider than 16:9 shows more of
// the world at the sides. The HUD stays 16:9 in the middle. In this text, k is the aspect of the
// window divided by 16:9. The maximum is 32:9. Wider windows get black bars.
//
// Camera. The camera keeps its vertical extent and gets its width from its aspect (camera +0x18,
// 1.8246 in widescreen, Camera_SetAspect). If the aspect is k times wider, the camera shows k
// times more. The game culls and selects objects with the same camera.
//
// Renderer. The EFB keeps its 640 x 528 coordinates, but it is k times wider in pixels
// (gx/renderer.cpp). The 3D picture is then correct, but the HUD is stretched. Two orthographic
// projections draw the HUD: one for pictures and boxes, and one for text. The game thread marks
// them in the command stream, and the renderer makes these draws k times narrower. Flat draws
// across the full width do not change, for example the dark layer behind a menu. All other flat
// draws also keep the full width, because they are full-screen passes.
//
// Pointer. The pointer uses the 16:9 coordinates of the HUD, so the cursor stays below the mouse
// (input/input.cpp). At the sides, its position is more than 1 or less than -1. To select a 3D
// object, the screen-to-ray function of the game runs with a projection that is k times narrower.
//
// Cutscenes keep their 16:9 picture, with black bars at the sides.
//
// The game thread calculates k one time for each frame. It sends k to the renderer as a marker in
// the command stream, so the two change on the same frame.
#include "memory.h"
#include "../config.h"
#include "../game_addrs.h"
#include "../gx/video.h"
#include "../log.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <unordered_map>

bool GX_WriteRuntimeBP(uint32_t reg, uint32_t value);   // gx/gx_fifo.cpp
bool Fov_InCutscene();                                   // kernel/fov.cpp

namespace
{
constexpr uint32_t kWideReg = 0x7F;      // gx/renderer.cpp
constexpr uint32_t kHudReg = 0x7E;
constexpr float kMaxWide = 2.0f;         // 32:9

// game thread only
float s_k = 1.0f;                        // this frame's widening (1: 16:9)
bool s_sent = false;                     // the renderer has been told s_k
std::unordered_map<uint32_t, float> s_gameAspect;   // camera -> the aspect the game gave it
std::atomic<float> s_pointerScaleX{ 1.0f }, s_pointerScaleY{ 1.0f };

float ReadF(uint32_t a) { return std::bit_cast<float>(Read32(a)); }
void WriteF(uint32_t a, float v) { Write32(a, std::bit_cast<uint32_t>(v)); }

uint32_t MainCamera()
{
    uint32_t cc = Read32(GameAddr(GA::g_CameraController));
    return cc ? Read32(cc + 8) : 0;
}

// the widening wanted for the coming frame
float Wanted()
{
    if (!g_config.ultrawide || !g_config.widescreen || Fov_InCutscene() || !MainCamera()) return 1.0f;
    const float k = Video_ClientAspect() / (16.0f / 9.0f);
    return k < 1.01f ? 1.0f : std::min(k, kMaxWide);
}
}

// the camera's aspect, k times wider for the main camera (others are fixed once they become it)
PPC_OVERRIDE(Camera_SetAspect)
{
    const uint32_t cam = ctx.r[3];
    s_gameAspect[cam] = (float)ctx.f[1].f64;
    if (cam == MainCamera() && s_k != 1.0f) ctx.f[1].f64 *= s_k;
    PPC_ORIGINAL(Camera_SetAspect);
}

// the HUD's two orthographic projections: tagged for the renderer, which draws them 16:9 in the
// middle (but lets a flat full-width element, such as the darkening behind a menu, span the width)
PPC_OVERRIDE(GXSetProjection)
{
    if (s_k != 1.0f && ctx.r[4] == 1 &&
        (ctx.lr == GameAddr(GA::HudCanvasProjectionRet) || ctx.lr == GameAddr(GA::HudTextProjectionRet)))
        GX_WriteRuntimeBP(kHudReg, 1);
    PPC_ORIGINAL(GXSetProjection);
}

// a point on screen to a world ray: the point is in the HUD's 16:9 coordinates, so the ray goes
// through the projection k times narrower (its +0x68 term turns screen x into the ray's slope)
PPC_OVERRIDE(Camera_ScreenToRay)
{
    const uint32_t cam = ctx.r[3];
    if (s_k == 1.0f || cam != MainCamera())
    {
        PPC_ORIGINAL(Camera_ScreenToRay);
        return;
    }
    const uint32_t m00 = Read32(cam + 0x68);
    WriteF(cam + 0x68, std::bit_cast<float>(m00) * s_k);
    PPC_ORIGINAL(Camera_ScreenToRay);
    Write32(cam + 0x68, m00);
}

// The pointer uses the coordinates of the HUD (input/input.cpp): -1 to 1 across the 16:9 or 4:3
// picture. These factors tell how many times the window is wider (x) or taller (y) than that
// picture. Positions in the bars, or at the sides of a wider picture, are outside -1 to 1.
void Ultrawide_PointerScale(float& x, float& y)
{
    x = s_pointerScaleX.load();
    y = s_pointerScaleY.load();
}

// game thread, once per frame outside any game call (kernel/debug_lua.cpp)
void Ultrawide_GameTick(PPCContext& ctx, uint8_t* base)
{
    const float k = Wanted();
    if (k != s_k || !s_sent)
    {
        if (!GX_WriteRuntimeBP(kWideReg, (uint32_t)(k * 65536.0f + 0.5f))) return;   // recording a display list
        if (k != s_k) LOG_INFO("ultrawide: {:.3f} times as wide as 16:9{}", k, Fov_InCutscene() ? " (a cutscene: 16:9)" : "");
        s_k = k;
        s_sent = true;
    }
    const float hud = g_config.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f, window = Video_ClientAspect();
    s_pointerScaleX = std::max(1.0f, window / hud);
    s_pointerScaleY = std::max(1.0f, hud / window);
    // the main camera's aspect for this k, rebuilt at once so this frame draws with it
    const uint32_t cam = MainCamera();
    auto it = cam ? s_gameAspect.find(cam) : s_gameAspect.end();
    if (it == s_gameAspect.end() || std::fabs(ReadF(cam + 0x18) - it->second * s_k) < 1e-4f) return;
    PPCContext saved = ctx;
    ctx.r[3] = cam;
    ctx.f[1].f64 = it->second;
    PPC_CALL_INDIRECT(GameAddr(GA::Camera_SetAspect));   // the override widens it
    ctx.r[3] = cam;
    PPC_CALL_INDIRECT(GameAddr(GA::Camera_UpdateMatrices));
    ctx = saved;
}
