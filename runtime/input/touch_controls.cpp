// On-screen touch controls (touch_controls.h). Android only.
//
// Three threads use this file. The window thread gets the finger events and finds the control
// under each finger. The render thread places the controls for the screen and draws them (in the
// ImGui frame of the overlay). The input thread reads the buttons, the stick and the pointer. One
// lock protects the state.
//
// Sizes are in millimetres, so the controls have the same size on each screen. Android reports
// its pixel density as a display scale (1 = 160 dpi), and the overlay converts it to pixels per
// millimetre. A small screen makes everything smaller, and F1 > Input > Touch controls > Size
// changes the size.
#include "touch_controls.h"

#ifdef __ANDROID__
#include "../config.h"
#include "../log.h"
#include "../ui/i18n.h"
#include "../ui/overlay.h"

#include <SDL3/SDL.h>
#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <iterator>
#include <mutex>
#include <vector>

namespace
{
enum class Kind : uint8_t { Stick, Button, DPad, Gear };
enum class Icon : uint8_t { Text, Minus, Plus, Home, Gear };

struct Def
{
    Kind kind;
    uint32_t bit;        // BTN_*. A button without a bit is Shake.
    const char* label;   // Icon::Text (English; "Shake" is translated)
    Icon icon;
    float ax, ay;        // anchor in the safe area: 0 left/top, 0.5 center, 1 right/bottom
    float dx, dy;        // offset from the anchor, millimetres at 100%
    float r;             // radius, millimetres (a pill: half its height)
    float hw;            // a pill: half its width, millimetres. 0: a circle
    bool slide;          // a finger can slide onto it from another button of this kind
};

// The right thumb has A, with B, Z, C and Shake round it and the D-pad above them. The left
// thumb has the stick. 1 and 2 are at the top left, -, HOME and + at the top center (in the
// sequence of the Wii Remote), and the gear at the top right.
constexpr Def kDefs[] = {
    { Kind::Stick, 0, nullptr, Icon::Text, 0.0f, 1.0f, 22.0f, -22.0f, 11.0f, 0.0f, false },
    { Kind::Button, BTN_A, "A", Icon::Text, 1.0f, 1.0f, -15.0f, -15.0f, 8.5f, 0.0f, true },
    { Kind::Button, BTN_B, "B", Icon::Text, 1.0f, 1.0f, -32.0f, -8.5f, 6.5f, 0.0f, true },
    { Kind::Button, BTN_Z, "Z", Icon::Text, 1.0f, 1.0f, -29.0f, -26.0f, 6.0f, 0.0f, true },
    { Kind::Button, BTN_C, "C", Icon::Text, 1.0f, 1.0f, -12.0f, -32.0f, 5.5f, 0.0f, true },
    { Kind::Button, 0, "Shake", Icon::Text, 1.0f, 1.0f, -48.0f, -7.0f, 4.0f, 7.0f, true },
    { Kind::DPad, 0, nullptr, Icon::Text, 1.0f, 1.0f, -28.0f, -46.0f, 10.5f, 0.0f, false },
    { Kind::Button, BTN_1, "1", Icon::Text, 0.0f, 0.0f, 9.0f, 9.0f, 4.8f, 0.0f, false },
    { Kind::Button, BTN_2, "2", Icon::Text, 0.0f, 0.0f, 21.0f, 9.0f, 4.8f, 0.0f, false },
    { Kind::Button, BTN_MINUS, nullptr, Icon::Minus, 0.5f, 0.0f, -12.0f, 8.0f, 4.8f, 0.0f, false },
    { Kind::Button, BTN_HOME, nullptr, Icon::Home, 0.5f, 0.0f, 0.0f, 8.0f, 4.8f, 0.0f, false },
    { Kind::Button, BTN_PLUS, nullptr, Icon::Plus, 0.5f, 0.0f, 12.0f, 8.0f, 4.8f, 0.0f, false },
    { Kind::Gear, 0, nullptr, Icon::Gear, 1.0f, 0.0f, -9.0f, 9.0f, 5.0f, 0.0f, false },
};
constexpr int kCount = (int)std::size(kDefs);
constexpr int kStick = 0;
constexpr float kTopRowBottomMm = 8.0f + 4.8f;   // the lowest point of the top row, at 100%

// At 100%, the controls need this much of the safe area (millimetres). A smaller screen makes them
// smaller.
constexpr float kNeedW = 115.0f, kNeedH = 60.0f;
constexpr float kSlackMm = 1.5f;       // a touch this near a control still hits it
constexpr float kStickReach = 1.55f;   // a touch this far from the stick's center (in radii) takes the stick
constexpr float kStickDead = 0.10f;    // dead zone of the stick (fraction of its radius)
constexpr float kDPadDead = 0.25f;     // dead zone in the middle of the D-pad

// A short tap on a free part of the screen presses A (config touch_tap_a). A starts some time
// after the touch, so that the game sees the pointer at the new place first.
constexpr uint64_t kTapMaxMs = 350;    // longer touches only point
constexpr float kTapSlopMm = 3.0f;     // a finger that moves more only points
constexpr uint64_t kTapDelayMs = 60;   // from the touch to A
constexpr uint64_t kTapHoldMs = 100;   // A is held this long: the game sees it in 2 frames or more

constexpr int kPointer = -2;   // the finger moves the pointer
constexpr int kIgnored = -3;   // the finger does nothing until it lifts

struct Placed
{
    float x, y, r, hw;   // pixels
};

struct Layout
{
    bool valid = false;
    float w = 0, h = 0;      // the target the controls are drawn on (the window's pixels)
    float pxPerMm = 1;       // of the screen
    float mm = 1;            // pixels per millimetre at the chosen size
    float safe[4] = {};
    Placed p[kCount] = {};
};

struct Finger
{
    SDL_TouchID touch;
    SDL_FingerID id;
    int control;         // index into kDefs, kPointer or kIgnored
    float x, y;          // pixels
    float x0, y0;        // where it touched
    float moved;         // the largest distance from (x0, y0), pixels
    uint64_t downMs;
};

std::mutex s_mutex;
Layout s_layout;
std::vector<Finger> s_fingers;
bool s_hidden = false;           // a gamepad is in use
// made from the fingers (Recompute)
uint32_t s_buttons = 0;
bool s_shake = false;
int8_t s_stickX = 0, s_stickY = 0;
float s_baseX = 0, s_baseY = 0;  // the stick's center while a finger holds it (pixels)
float s_knobX = 0, s_knobY = 0;
bool s_stickHeld = false;
bool s_pointerHeld = false;
// the pointer, as fractions of the window
bool s_pointerNew = false;
float s_pu = 0.5f, s_pv = 0.5f;
uint64_t s_tapFrom = 0, s_tapUntil = 0;

std::atomic<bool> s_mouseIsTouch{ true };   // no mouse seen yet

bool Enabled() { return g_config.touchControls && !Overlay_IsOpen() && !Input_ScriptActive(); }

// The distance in pixels from (x, y) to the edge of control i. Negative inside.
float Distance(const Layout& L, int i, float x, float y)
{
    const Placed& p = L.p[i];
    if (kDefs[i].kind == Kind::Stick) return std::hypot(x - p.x, y - p.y) - p.r * kStickReach;
    const float dx = std::max(std::fabs(x - p.x) - std::max(p.hw - p.r, 0.0f), 0.0f);
    return std::hypot(dx, y - p.y) - p.r;
}

// The control under (x, y), or -1. slideFrom >= 0: only buttons that a finger on that button can
// slide onto.
int HitTest(const Layout& L, float x, float y, int slideFrom = -1)
{
    int best = -1;
    float bestD = kSlackMm * L.mm;
    for (int i = 0; i < kCount; i++)
    {
        if (slideFrom >= 0 && (!kDefs[i].slide || !kDefs[slideFrom].slide)) continue;
        const float d = Distance(L, i, x, y);
        if (d < bestD) best = i, bestD = d;
    }
    return best;
}

// D-pad directions for a finger at (dx, dy) pixels from its center. The four main directions
// have 60 degrees each and the diagonals 30 degrees, so a press up seldom becomes up-left.
uint32_t DPadBits(float dx, float dy, float r)
{
    if (std::hypot(dx, dy) < r * kDPadDead) return 0;
    float a = std::atan2(-dy, dx) * 57.2957795f;   // 0 = right, 90 = up
    if (a < 0) a += 360.0f;
    if (a < 30 || a >= 330) return BTN_RIGHT;
    if (a < 60) return BTN_RIGHT | BTN_UP;
    if (a < 120) return BTN_UP;
    if (a < 150) return BTN_UP | BTN_LEFT;
    if (a < 210) return BTN_LEFT;
    if (a < 240) return BTN_LEFT | BTN_DOWN;
    if (a < 300) return BTN_DOWN;
    return BTN_DOWN | BTN_RIGHT;
}

// The buttons, the stick and Shake from the fingers (with s_mutex held)
void Recompute()
{
    uint32_t buttons = 0;
    bool shake = false, stick = false, pointer = false;
    float sx = 0, sy = 0;
    for (const Finger& f : s_fingers)
    {
        if (f.control == kPointer) pointer = true;
        if (f.control < 0) continue;
        const Def& d = kDefs[f.control];
        const Placed& p = s_layout.p[f.control];
        switch (d.kind)
        {
        case Kind::Button:
            if (d.bit) buttons |= d.bit;
            else shake = true;
            break;
        case Kind::DPad:
            buttons |= DPadBits(f.x - p.x, f.y - p.y, p.r);
            break;
        case Kind::Stick:
        {
            stick = true;
            float dx = f.x - s_baseX, dy = f.y - s_baseY;
            float m = std::hypot(dx, dy) / std::max(p.r, 1.0f);
            if (m > 1.0f) dx /= m, dy /= m, m = 1.0f;
            s_knobX = s_baseX + dx;
            s_knobY = s_baseY + dy;
            if (m >= kStickDead)
            {
                const float k = (m - kStickDead) / (1.0f - kStickDead) / m / std::max(p.r, 1.0f);
                sx = dx * k;
                sy = -dy * k;   // up is positive
            }
            break;
        }
        case Kind::Gear:
            break;
        }
    }
    s_buttons = buttons;
    s_shake = shake;
    s_stickHeld = stick;
    s_pointerHeld = pointer;
    s_stickX = (int8_t)std::lround(std::clamp(sx, -1.0f, 1.0f) * 100.0f);   // the -100..100 of a Nunchuk
    s_stickY = (int8_t)std::lround(std::clamp(sy, -1.0f, 1.0f) * 100.0f);
}

void ReleaseAll()
{
    if (s_fingers.empty()) return;
    s_fingers.clear();
    Recompute();
}

Finger* FindFinger(const SDL_TouchFingerEvent& t)
{
    for (Finger& f : s_fingers)
        if (f.touch == t.touchID && f.id == t.fingerID) return &f;
    return nullptr;
}

bool FingerDown(const SDL_TouchFingerEvent& t)
{
    // SDL makes touches from a real mouse too (SDL_HINT_MOUSE_TOUCH_EVENTS): the mouse code
    // handles the mouse
    if (t.touchID == SDL_MOUSE_TOUCHID) return false;
    std::lock_guard lk(s_mutex);
    if (!Enabled())
    {
        ReleaseAll();
        return false;
    }
    Finger f{ t.touchID, t.fingerID, kPointer, 0, 0, 0, 0, 0, SDL_GetTicks() };
    if (s_hidden)
    {
        // the first touch after gamepad play only shows the controls again
        s_hidden = false;
        LOG_INFO("touch controls: shown again");
        f.control = kIgnored;
    }
    else if (s_layout.valid)
    {
        f.x = f.x0 = t.x * s_layout.w;
        f.y = f.y0 = t.y * s_layout.h;
        const int c = HitTest(s_layout, f.x, f.y);
        if (c >= 0) f.control = c;
        if (c == kStick && s_stickHeld)
            f.control = kIgnored;   // one thumb at a time on the stick
        else if (c == kStick)
        {
            // the stick centers where the thumb touches, inside the safe area
            const Placed& p = s_layout.p[kStick];
            s_baseX = std::clamp(f.x, s_layout.safe[0] + p.r, std::max(s_layout.safe[0] + p.r, s_layout.safe[2] - p.r));
            s_baseY = std::clamp(f.y, s_layout.safe[1] + p.r, std::max(s_layout.safe[1] + p.r, s_layout.safe[3] - p.r));
        }
    }
    if (f.control == kPointer)
    {
        s_pu = t.x;
        s_pv = t.y;
        s_pointerNew = true;
    }
    s_fingers.push_back(f);
    Recompute();
    return true;
}

bool FingerMotion(const SDL_TouchFingerEvent& t)
{
    std::lock_guard lk(s_mutex);
    Finger* f = FindFinger(t);
    if (!f) return false;
    if (!Enabled())
    {
        ReleaseAll();
        return false;
    }
    f->x = t.x * s_layout.w;
    f->y = t.y * s_layout.h;
    f->moved = std::max(f->moved, std::hypot(f->x - f->x0, f->y - f->y0));
    if (f->control == kPointer)
    {
        s_pu = std::clamp(t.x, 0.0f, 1.0f);
        s_pv = std::clamp(t.y, 0.0f, 1.0f);
        s_pointerNew = true;
    }
    else if (f->control >= 0 && kDefs[f->control].slide && s_layout.valid)
    {
        // a thumb can slide from B to A, for example. Off the buttons it keeps the last one.
        const int c = HitTest(s_layout, f->x, f->y, f->control);
        if (c >= 0) f->control = c;
    }
    Recompute();
    return true;
}

bool FingerUp(const SDL_TouchFingerEvent& t, bool canceled)
{
    bool openSettings = false;
    {
        std::lock_guard lk(s_mutex);
        Finger* found = FindFinger(t);
        if (!found) return false;
        const Finger f = *found;
        s_fingers.erase(s_fingers.begin() + (found - s_fingers.data()));
        Recompute();
        if (canceled || !Enabled()) return true;
        const uint64_t now = SDL_GetTicks();
        if (f.control == kPointer && g_config.touchTapA && now - f.downMs <= kTapMaxMs &&
            f.moved <= kTapSlopMm * s_layout.pxPerMm)
        {
            s_tapFrom = std::max(now, f.downMs + kTapDelayMs);
            s_tapUntil = s_tapFrom + kTapHoldMs;
        }
        // the gear works when the finger lifts on it, as a button of the overlay does
        if (f.control >= 0 && kDefs[f.control].kind == Kind::Gear && s_layout.valid)
            openSettings = Distance(s_layout, f.control, t.x * s_layout.w, t.y * s_layout.h) < kSlackMm * s_layout.mm;
    }
    if (openSettings) Overlay_Toggle();
    return true;
}

// ---------------------------------------------------------------- drawing
ImU32 Col(int r, int g, int b, float a) { return IM_COL32(r, g, b, (int)std::clamp(a * 255.0f, 0.0f, 255.0f)); }

void DrawLabel(ImDrawList* dl, const char* text, ImVec2 c, float size, float maxW, ImU32 col)
{
    ImFont* font = ImGui::GetFont();
    ImVec2 ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    if (ts.x > maxW && ts.x > 0)
    {
        size *= maxW / ts.x;
        ts = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    }
    dl->AddText(font, size, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col, text);
}

void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float r, ImU32 col)
{
    switch (icon)
    {
    case Icon::Minus:
        dl->AddRectFilled(ImVec2(c.x - 0.5f * r, c.y - 0.1f * r), ImVec2(c.x + 0.5f * r, c.y + 0.1f * r), col, 0.05f * r);
        break;
    case Icon::Plus:
        dl->AddRectFilled(ImVec2(c.x - 0.5f * r, c.y - 0.1f * r), ImVec2(c.x + 0.5f * r, c.y + 0.1f * r), col, 0.05f * r);
        dl->AddRectFilled(ImVec2(c.x - 0.1f * r, c.y - 0.5f * r), ImVec2(c.x + 0.1f * r, c.y + 0.5f * r), col, 0.05f * r);
        break;
    case Icon::Home:
        dl->AddTriangleFilled(ImVec2(c.x, c.y - 0.6f * r), ImVec2(c.x - 0.62f * r, c.y - 0.02f * r), ImVec2(c.x + 0.62f * r, c.y - 0.02f * r), col);
        dl->AddRectFilled(ImVec2(c.x - 0.4f * r, c.y - 0.06f * r), ImVec2(c.x + 0.4f * r, c.y + 0.52f * r), col);
        break;
    case Icon::Gear:
        dl->AddCircle(c, 0.38f * r, col, 0, 0.22f * r);
        for (int i = 0; i < 8; i++)
        {
            const float a = i * 0.785398f, ux = std::cos(a), uy = std::sin(a);
            dl->AddLine(ImVec2(c.x + ux * 0.44f * r, c.y + uy * 0.44f * r), ImVec2(c.x + ux * 0.72f * r, c.y + uy * 0.72f * r), col, 0.24f * r);
        }
        break;
    case Icon::Text:
        break;
    }
}

Layout Place(float w, float h, float pxPerMm, const float safe[4])
{
    Layout L;
    L.valid = true;
    L.w = w;
    L.h = h;
    L.pxPerMm = std::max(pxPerMm, 0.1f);
    std::copy(safe, safe + 4, L.safe);
    const float sw = std::max(safe[2] - safe[0], 1.0f), sh = std::max(safe[3] - safe[1], 1.0f);
    const float fit = std::min({ 1.0f, sw / L.pxPerMm / kNeedW, sh / L.pxPerMm / kNeedH });
    L.mm = L.pxPerMm * std::clamp(g_config.touchScale, 50, 150) / 100.0f * fit;
    for (int i = 0; i < kCount; i++)
    {
        const Def& d = kDefs[i];
        L.p[i] = { safe[0] + d.ax * sw + d.dx * L.mm, safe[1] + d.ay * sh + d.dy * L.mm, d.r * L.mm, d.hw * L.mm };
    }
    return L;
}
}   // namespace

bool TouchControls_HandleEvent(const SDL_Event& e)
{
    auto touchMouse = [](SDL_MouseID which) { return which == SDL_TOUCH_MOUSEID || which == SDL_PEN_MOUSEID; };
    switch (e.type)
    {
    case SDL_EVENT_MOUSE_MOTION:
        s_mouseIsTouch = touchMouse(e.motion.which);
        return false;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        s_mouseIsTouch = touchMouse(e.button.which);
        return false;
    case SDL_EVENT_FINGER_DOWN:
        return FingerDown(e.tfinger);
    case SDL_EVENT_FINGER_MOTION:
        return FingerMotion(e.tfinger);
    case SDL_EVENT_FINGER_UP:
        return FingerUp(e.tfinger, false);
    case SDL_EVENT_FINGER_CANCELED:
        return FingerUp(e.tfinger, true);
    default:
        return false;
    }
}

bool TouchControls_MouseIsTouch() { return s_mouseIsTouch; }

bool TouchControls_Visible()
{
    std::lock_guard lk(s_mutex);
    return Enabled() && !s_hidden;
}

float TouchControls_TopReserve()
{
    std::lock_guard lk(s_mutex);
    if (!s_layout.valid || !Enabled() || s_hidden) return 0.0f;
    return s_layout.safe[1] + (kTopRowBottomMm + kSlackMm) * s_layout.mm;
}

void TouchControls_Draw(ImDrawList* dl, float w, float h, float pxPerMm, const float safe[4])
{
    const Layout L = Place(w, h, pxPerMm, safe);
    bool down[kCount] = {};
    uint32_t buttons;
    bool stickHeld;
    float baseX, baseY, knobX, knobY;
    {
        std::lock_guard lk(s_mutex);
        s_layout = L;
        if (!Enabled() || s_hidden)
        {
            ReleaseAll();
            return;
        }
        for (const Finger& f : s_fingers)
            if (f.control >= 0) down[f.control] = true;
        buttons = s_buttons;
        stickHeld = s_stickHeld;
        baseX = s_baseX, baseY = s_baseY, knobX = s_knobX, knobY = s_knobY;
    }
    if (!dl) return;
    const float a = std::clamp(g_config.touchOpacity, 10, 100) / 100.0f;
    const ImU32 fill = Col(16, 20, 28, 0.45f * a), fillDown = Col(235, 240, 255, 0.6f * a);
    const ImU32 line = Col(255, 255, 255, 0.65f * a), text = Col(255, 255, 255, 0.92f * a), textDown = Col(16, 20, 28, 0.92f * a);
    const float thick = std::max(1.5f, 0.3f * L.mm);

    for (int i = 0; i < kCount; i++)
    {
        const Def& d = kDefs[i];
        const Placed& p = L.p[i];
        const ImVec2 c(p.x, p.y);
        switch (d.kind)
        {
        case Kind::Stick:
        {
            // the base where the thumb touched, else at rest; the knob follows the thumb
            const ImVec2 base = stickHeld ? ImVec2(baseX, baseY) : c;
            const ImVec2 knob = stickHeld ? ImVec2(knobX, knobY) : c;
            dl->AddCircleFilled(base, p.r, fill);
            dl->AddCircle(base, p.r, line, 0, thick);
            dl->AddCircleFilled(knob, p.r * 0.45f, stickHeld ? fillDown : Col(255, 255, 255, 0.35f * a));
            dl->AddCircle(knob, p.r * 0.45f, line, 0, thick);
            break;
        }
        case Kind::DPad:
        {
            // a cross of three cells each way; the pressed arms are light
            const float t = p.r / 3.0f, rr = 0.3f * t;
            dl->AddRectFilled(ImVec2(c.x - p.r, c.y - t), ImVec2(c.x + p.r, c.y + t), fill, rr);
            dl->AddRectFilled(ImVec2(c.x - t, c.y - p.r), ImVec2(c.x + t, c.y - t), fill, rr);
            dl->AddRectFilled(ImVec2(c.x - t, c.y + t), ImVec2(c.x + t, c.y + p.r), fill, rr);
            struct Arm { uint32_t bit; float ux, uy; };
            static const Arm kArms[] = { { BTN_UP, 0, -1 }, { BTN_DOWN, 0, 1 }, { BTN_LEFT, -1, 0 }, { BTN_RIGHT, 1, 0 } };
            for (const Arm& arm : kArms)
            {
                const bool on = down[i] && (buttons & arm.bit);
                // the arm's cell: from t to r along (ux, uy), 2t wide
                const float x0 = c.x + (arm.ux != 0 ? arm.ux * t : -t), x1 = c.x + (arm.ux != 0 ? arm.ux * p.r : t);
                const float y0 = c.y + (arm.uy != 0 ? arm.uy * t : -t), y1 = c.y + (arm.uy != 0 ? arm.uy * p.r : t);
                const ImVec2 lo(std::min(x0, x1), std::min(y0, y1)), hi(std::max(x0, x1), std::max(y0, y1));
                if (on) dl->AddRectFilled(lo, hi, fillDown, rr);
                // an arrow in the middle of the cell
                const ImVec2 m(c.x + arm.ux * 2.0f * t, c.y + arm.uy * 2.0f * t);
                const float s = 0.45f * t, px = -arm.uy, py = arm.ux;
                dl->AddTriangleFilled(ImVec2(m.x + arm.ux * s, m.y + arm.uy * s), ImVec2(m.x - arm.ux * s * 0.6f + px * s, m.y - arm.uy * s * 0.6f + py * s),
                                      ImVec2(m.x - arm.ux * s * 0.6f - px * s, m.y - arm.uy * s * 0.6f - py * s), on ? textDown : text);
            }
            // the outline of the cross
            const ImVec2 pts[12] = { { c.x - t, c.y - p.r }, { c.x + t, c.y - p.r }, { c.x + t, c.y - t }, { c.x + p.r, c.y - t },
                                     { c.x + p.r, c.y + t }, { c.x + t, c.y + t }, { c.x + t, c.y + p.r }, { c.x - t, c.y + p.r },
                                     { c.x - t, c.y + t }, { c.x - p.r, c.y + t }, { c.x - p.r, c.y - t }, { c.x - t, c.y - t } };
            dl->AddPolyline(pts, 12, line, thick, ImDrawFlags_Closed);
            break;
        }
        case Kind::Button:
        case Kind::Gear:
        {
            const ImU32 bg = down[i] ? fillDown : fill, fg = down[i] ? textDown : text;
            if (p.hw > p.r)
            {
                const ImVec2 lo(c.x - p.hw, c.y - p.r), hi(c.x + p.hw, c.y + p.r);
                dl->AddRectFilled(lo, hi, bg, p.r);
                dl->AddRect(lo, hi, line, p.r, thick);
            }
            else
            {
                dl->AddCircleFilled(c, p.r, bg);
                dl->AddCircle(c, p.r, line, 0, thick);
            }
            if (d.icon != Icon::Text) DrawIcon(dl, d.icon, c, p.r, fg);
            else if (d.label)
            {
                const bool word = d.label[0] && d.label[1];
                const char* label = d.bit ? d.label : TR(d.label);
                DrawLabel(dl, label, c, word ? p.r * 1.1f : p.r * 1.15f, word ? 2.0f * p.hw - p.r : 1.6f * p.r, fg);
            }
            break;
        }
        }
    }
}

bool TouchControls_Read(TouchInput& out)
{
    std::lock_guard lk(s_mutex);
    out = {};
    if (!g_config.touchControls || s_hidden)
    {
        s_pointerNew = false;
        return false;
    }
    if (Overlay_IsOpen()) ReleaseAll();
    out.pad.buttons = s_buttons;
    const uint64_t now = SDL_GetTicks();
    if (now >= s_tapFrom && now < s_tapUntil) out.pad.buttons |= BTN_A;
    out.pad.stickX = s_stickX;
    out.pad.stickY = s_stickY;
    if (s_shake) out.pad.triggerR = 255;
    // a finger that rests on the screen keeps the pointer there (no idle time-out)
    out.pointer = s_pointerNew || s_pointerHeld;
    out.u = s_pu;
    out.v = s_pv;
    s_pointerNew = false;
    return true;
}

void TouchControls_GamepadUsed()
{
    std::lock_guard lk(s_mutex);
    if (s_hidden || !g_config.touchControls) return;
    s_hidden = true;
    ReleaseAll();
    LOG_INFO("touch controls: hidden while a gamepad is in use (touch the screen to show them)");
}

#else   // no touch controls on this platform

bool TouchControls_HandleEvent(const SDL_Event&) { return false; }
bool TouchControls_MouseIsTouch() { return false; }
bool TouchControls_Visible() { return false; }
void TouchControls_Draw(ImDrawList*, float, float, float, const float*) {}
float TouchControls_TopReserve() { return 0.0f; }
bool TouchControls_Read(TouchInput& out)
{
    out = {};
    return false;
}
void TouchControls_GamepadUsed() {}

#endif
