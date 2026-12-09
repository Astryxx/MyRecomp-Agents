#include "mouse_camera.h"
#include "bindings.h"
#include "../config.h"
#include "../game_addrs.h"
#include "../kernel/memory.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <mutex>

namespace
{
// At 100% speed: a quarter of a degree of turn per pixel (a 1440-pixel drag turns the camera all
// the way round), and the whole tilt range (-1..1) in 400 pixels.
constexpr float kYawPerPixel = 0.25f;
constexpr float kTiltPerPixel = 2.0f / 400.0f;
constexpr float kClickSlop = 4.0f;            // pixels of movement that still count as a click
constexpr uint64_t kStaleMs = 100;            // turns gathered while the camera did not read them

// camera fields (CameraRotateInput in tools/game_addrs.txt)
constexpr uint32_t kCamTilt = 0x84, kCamYaw = 0x88, kCamYawLocked = 0x18A;

std::mutex s_keysMutex;
std::vector<int> s_keys;                      // "Turn camera" bindings

// window thread only
SDL_Window* s_win = nullptr;
float s_startX = 0, s_startY = 0;             // where the drag started (the pointer stays there)
int s_dragCode = 0;
float s_moved = 0;                            // pixels moved during this drag (|dx| + |dy|)

std::atomic<bool> s_dragging = false;
std::atomic<int> s_click = 0;

std::mutex s_turnMutex;
float s_dx = 0, s_dy = 0;                     // pixels not yet applied to the camera
uint64_t s_lastRead = 0;                      // SDL ticks of the camera's last read

float ReadF32(uint32_t a) { return std::bit_cast<float>(Read32(a)); }
void WriteF32(uint32_t a, float v) { Write32(a, std::bit_cast<uint32_t>(v)); }

int HeldTurnKey(SDL_Window* win)
{
    std::lock_guard lock(s_keysMutex);
    for (int code : s_keys)
        // a mouse button counts only over the window, as for the other mouse bindings
        if (Binding_Held(code) && (code < kMouseCode || SDL_GetMouseFocus() == win)) return code;
    return 0;
}

void EndDrag(bool click)
{
    SDL_SetWindowRelativeMouseMode(s_win, false);
    SDL_WarpMouseInWindow(s_win, s_startX, s_startY);
    s_dragging = false;
    if (click) s_click = s_dragCode;
}
}

void MouseCamera_SetKeys(const std::vector<int>& keys)
{
    std::lock_guard lock(s_keysMutex);
    s_keys = keys;
}

void MouseCamera_HandleEvent(const SDL_Event& e)
{
    if (e.type != SDL_EVENT_MOUSE_MOTION || !s_dragging) return;
    s_moved += std::fabs(e.motion.xrel) + std::fabs(e.motion.yrel);
    std::lock_guard lock(s_turnMutex);
    s_dx += e.motion.xrel;
    s_dy += e.motion.yrel;
}

void MouseCamera_WindowTick(SDL_Window* win, bool active)
{
    const int held = active ? HeldTurnKey(win) : 0;
    if (held && !s_dragging)
    {
        // relative mode: the system cursor (hidden; the game draws the pointer) stops at the
        // window's edges no more, and the motion events report every movement
        s_win = win;
        SDL_GetMouseState(&s_startX, &s_startY);
        s_dragCode = held;
        s_moved = 0;
        {
            std::lock_guard lock(s_turnMutex);
            s_dx = s_dy = 0;
        }
        SDL_SetWindowRelativeMouseMode(win, true);
        s_dragging = true;
    }
    else if (!held && s_dragging)
        EndDrag(active && s_moved < kClickSlop);   // focus lost or overlay opened: no click
}

bool MouseCamera_Dragging() { return s_dragging; }

int MouseCamera_TakeClick() { return s_click.exchange(0); }

// The follow camera's turn input, once per camera update: the D-pad as the game reads it, then
// the mouse's movement since the last update, applied to the camera as the D-pad's turn would
// be (mouse right = D-pad right; the game's invert option turns both over).
PPC_OVERRIDE(CameraRotateInput)
{
    const uint32_t cam = ctx.r[3];
    PPC_ORIGINAL(CameraRotateInput);

    float dx, dy;
    {
        std::lock_guard lock(s_turnMutex);
        const uint64_t now = SDL_GetTicks();
        const bool stale = now - s_lastRead > kStaleMs;   // menus, cutscenes: the camera was not turning
        s_lastRead = now;
        dx = stale ? 0 : s_dx;
        dy = stale ? 0 : s_dy;
        s_dx = s_dy = 0;
    }
    if (dx == 0 && dy == 0) return;

    const float speed = g_config.mouseCameraSpeed / 100.0f;
    if (dx != 0 && Read8(cam + kCamYawLocked) == 0)
    {
        float turn = dx * kYawPerPixel * speed;
        if (Read8(GameAddr(GA::CameraInvertX))) turn = -turn;
        float yaw = ReadF32(cam + kCamYaw) - turn;     // the D-pad: yaw -= 90 * x * dt
        yaw = std::remainder(yaw, 360.0f);             // -180..180, as the game keeps it
        if (yaw >= 180.0f) yaw -= 360.0f;
        WriteF32(cam + kCamYaw, yaw);
    }
    if (dy != 0)
    {
        // mouse up = D-pad up (tilt += 3 * y * dt)
        float tilt = -dy * kTiltPerPixel * speed;
        if (g_config.mouseCameraInvertY) tilt = -tilt;
        WriteF32(cam + kCamTilt, std::clamp(ReadF32(cam + kCamTilt) + tilt, -1.0f, 1.0f));
    }
}
