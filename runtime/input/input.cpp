// Player input: keyboard, mouse, gamepads (gamepad.cpp) and scripts for test runs.
//
// Keyboard. The keys operate only while the game window has the focus. config.ini [Keyboard]
// contains the bindings, and input/bindings.cpp contains the defaults. WASD is the Nunchuk stick,
// and IJKL moves the pointer. Q shakes the Nunchuk and E shakes the Wii Remote (motion.cpp).
//
// Mouse. The mouse moves the pointer. Its buttons have bindings in the same way as keys, and
// operate only in the window.
//
// Touch (Android). The on-screen controls (touch_controls.cpp) press Wii buttons, move the
// Nunchuk stick and shake. A finger on a free part of the screen moves the pointer. SDL also
// moves its mouse for touches, for the settings overlay: that mouse is not mouse input here.
#include "dsu.h"
#ifdef __ANDROID__
#include "touch_controls.h"
#endif
#include "wiimote_real.h"
#include "input.h"
#include "../kernel/host.h"
#include "gamepad.h"
#include "bindings.h"
#include "mouse_camera.h"
#include "text_entry.h"
#include "../config.h"
#include "../gx/video.h"
#include "../log.h"
#include "../tas/tas.h"
#include "../ui/overlay.h"
#include "../ui/settings_ui.h"
#include "../kernel/memory.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <format>
#include <mutex>
#include <string>
#include <vector>
#include <SDL3/SDL.h>

extern uint32_t g_captureFrame, g_framesPresented;   // renderer.cpp (script "capture")
void Console_PressReset();                           // ios/dev_es.cpp (STM event hook)

void Ultrawide_PointerScale(float& x, float& y);   // kernel/ultrawide.cpp

namespace
{
constexpr int8_t kStickMax = 100;   // a real GameCube stick reaches about +-100 at its gate

std::mutex s_lock;
bool s_inited = false;
uint64_t s_lastPoll = 0;
PadState s_pad{};
PointerState s_pointer{};

// The pointer: the mouse while it moves over the window, else a virtual pointer the right
// stick (or IJKL) pushes around. Screen edges in the game's pointer coordinates follow
// from the calibration in ReadKeyboardMouse.
constexpr float kPtrMinX = -1.0f, kPtrMaxX = 1.0f;   // the window's edges (input.h)
constexpr float kPtrMinY = -1.0f, kPtrMaxY = 1.0f;
constexpr float kPtrSpeed = 2.4f;   // pointer units per second at full deflection
float s_ptrX = 0, s_ptrY = 0;
struct MousePos { int x, y; };
MousePos s_lastMouse{ -1, -1 };
// The pointer is on the screen only while the player uses it. When the pointer is idle, it leaves
// the screen, as when a player points the Wii Remote away. The A button then operates the
// highlighted button again, and the game hides its interface.
constexpr uint64_t kPointerIdleMs = 8000;
uint64_t s_ptrUsed = 0;   // SDL_GetTicks of the last mouse move/click or right-stick push
bool s_ptrEver = false;

// ---------------------------------------------------------------- scripted input
#ifdef BKR_CALL_COUNTS
extern "C" uint32_t g_callCounts[0x200000] = {};
#endif
struct ScriptEvent
{
    uint32_t frame;
    std::string action;
    std::vector<std::string> args;
};
std::vector<ScriptEvent> s_script;
size_t s_scriptPos = 0;
bool s_scripted = false;
std::atomic<uint32_t> s_frame{ 0 };            // video fields (script frames)
std::vector<std::string> s_pendingShots;       // saved at the next present
bool s_quitPending = false;
uint32_t s_quitField = 0;
PadState s_scriptPad{};
PointerState s_scriptPointer{};
bool Scripted() { return s_scripted || Tas_Active(); }
std::string s_shotDir = ".";   // the working directory (out/ for tools/run_test.ps1)

uint32_t ButtonBit(const std::string& n)
{
    static const struct { const char* name; uint32_t bit; } kNames[] = {
        { "A", BTN_A }, { "B", BTN_B }, { "C", BTN_C }, { "Z", BTN_Z }, { "1", BTN_1 }, { "2", BTN_2 },
        { "PLUS", BTN_PLUS }, { "START", BTN_PLUS }, { "MINUS", BTN_MINUS }, { "HOME", BTN_HOME }, { "RESET", BTN_RESET },
        { "UP", BTN_UP }, { "DOWN", BTN_DOWN }, { "LEFT", BTN_LEFT }, { "RIGHT", BTN_RIGHT },
    };
    for (auto& k : kNames)
        if (Host_StrICmp(n.c_str(), k.name) == 0) return k.bit;
    LOG_WARN("script: unknown button {}", n);
    return 0;
}

int8_t StickArg(const std::string& s) { return (int8_t)std::clamp(atoi(s.c_str()), -127, 127); }

// Applies the events up to the current field (called with s_lock held). Screenshots and
// quitting wait for the next presented frame.
void RunScript()
{
    uint32_t frame = s_frame.load();
    while (s_scriptPos < s_script.size() && s_script[s_scriptPos].frame <= frame)
    {
        const ScriptEvent& e = s_script[s_scriptPos++];
        const auto& a = e.args;
        if (e.action == "press")
            for (auto& b : a) s_scriptPad.buttons |= ButtonBit(b);
        else if (e.action == "release")
            for (auto& b : a) s_scriptPad.buttons &= ~ButtonBit(b);
        else if (e.action == "stick" && a.size() == 2)
            s_scriptPad.stickX = StickArg(a[0]), s_scriptPad.stickY = StickArg(a[1]);
        else if (e.action == "cstick" && a.size() == 2)
            s_scriptPad.substickX = StickArg(a[0]), s_scriptPad.substickY = StickArg(a[1]);
        else if (e.action == "trigger" && a.size() == 2)
            s_scriptPad.triggerL = (uint8_t)atoi(a[0].c_str()), s_scriptPad.triggerR = (uint8_t)atoi(a[1].c_str());
        else if (e.action == "point" && a.size() == 2)
            s_scriptPointer.x = (float)atof(a[0].c_str()), s_scriptPointer.y = (float)atof(a[1].c_str()), s_scriptPointer.valid = true;
        else if (e.action == "nopoint")
            s_scriptPointer.valid = false;
        else if (e.action == "capture")
        {
            // renderer frame capture of the next presented frame (as --capture N): capture.txt,
            // capture_ps.hlsl, efbstep_*.bmp in the working directory
            g_captureFrame = g_framesPresented + 2;
        }
        else if (e.action == "shot")
            s_pendingShots.push_back(s_shotDir + "/" + (a.empty() ? "shot_" + std::to_string(frame) : a[0]) + ".bmp");
#ifdef BKR_CALL_COUNTS
        else if (e.action == "countsreset")
            memset(g_callCounts, 0, sizeof(g_callCounts));
        else if (e.action == "counts" && a.size() == 1)
        {
            // calls per game function since the last reset (index = (address - 0x80000000) / 4)
            std::string path = s_shotDir + "/" + a[0];
            if (FILE* f = fopen(path.c_str(), "wb"))
            {
                fwrite(g_callCounts, sizeof(g_callCounts), 1, f);
                fclose(f);
            }
            LOG_INFO("script: frame {} wrote call counts {}", frame, path);
        }
#endif
        else if (e.action == "peek" && !a.empty())
        {
            // peek ADDR [OFF...]: writes the word at ADDR to the log. Each OFF follows the pointer
            // of the last read: peek 0x80588ED8 0x2E4 = *(*(0x80588ED8) + 0x2E4)
            uint32_t addr = (uint32_t)strtoul(a[0].c_str(), nullptr, 16), v = 0;
            std::string msg = a[0];
            for (size_t i = 0;; i++)
            {
                bool mem1 = addr >= 0x80000000u && addr < 0x81800000u, mem2 = addr >= 0x90000000u && addr < 0x94000000u;
                if (!mem1 && !mem2) { msg += " -> (bad address)"; break; }
                v = Read32(addr);
                msg += std::format(" -> {:08X}", v);
                if (i + 1 >= a.size()) break;
                addr = v + (uint32_t)strtoul(a[i + 1].c_str(), nullptr, 16);
            }
            LOG_INFO("script: frame {} peek {}", frame, msg);
        }
        else if (e.action == "log")
        {
            std::string msg;
            for (auto& w : a) msg += w + " ";
            LOG_INFO("script: frame {}: {}", frame, msg);
        }
        else if (e.action == "quit" && !s_quitPending)
        {
            s_quitPending = true;
            s_quitField = frame;
        }
        else
            LOG_WARN("script: unknown action {} at frame {}", e.action, e.frame);
    }
}

// ---------------------------------------------------------------- keyboard and mouse
// While the game's keyboard screen takes typing (input/text_entry.cpp) the keyboard's keys
// press no buttons (F2 and F12 still do). A key still held when it closes (the Enter that
// accepted the name is also +) stays ignored until it is released.
bool s_typing = false;
std::vector<int> s_heldAfterTyping;

void UpdateTyping()
{
    const bool typing = TextEntry_Active();
    int n = 0;
    const bool* keys = SDL_GetKeyboardState(&n);
    if (s_typing && !typing)
        for (int sc = 0; sc < n; sc++)
            if (keys[sc]) s_heldAfterTyping.push_back(sc);
    s_typing = typing;
    std::erase_if(s_heldAfterTyping, [&](int sc) { return sc >= n || !keys[sc]; });
}

// a keyboard key (not a mouse button) bound to something is held and may act
bool KeyHeld(int vk)
{
    if (s_typing && !(vk >= SDL_SCANCODE_F1 && vk <= SDL_SCANCODE_F12)) return false;
    return Binding_Held(vk) && std::find(s_heldAfterTyping.begin(), s_heldAfterTyping.end(), vk) == s_heldAfterTyping.end();
}

bool Key(SDL_Scancode sc) { return KeyHeld(sc); }

bool IsMouseButton(int code) { return code >= kMouseCode; }

// keyboard and mouse bindings: key -> BTN_*, rebuilt when the settings change
bool s_keysReload = true;
std::vector<std::pair<int, uint32_t>> s_keys;
std::vector<int> s_turnKeys;   // the "Turn camera" keys (input/mouse_camera.cpp)

bool IsTurnKey(int vk) { return std::find(s_turnKeys.begin(), s_turnKeys.end(), vk) != s_turnKeys.end(); }

// A key that turns the camera can also have other functions. By default, the middle mouse button
// is also C. These functions operate as a short press when the player releases the key without a
// movement of the mouse. To hold C in build mode, use a different key.
constexpr uint64_t kClickTapMs = 80;
uint32_t s_clickBits = 0;
uint64_t s_clickUntil = 0;

void PointerUsed()
{
    s_ptrUsed = SDL_GetTicks();
    s_ptrEver = true;
}

void ReadKeyboardMouse(PadState& pad, PointerState& ptr)
{
    ptr = {};
    if (!Video_HasFocus()) return;

    if (s_keysReload)
    {
        s_keysReload = false;
        s_keys.clear();
        for (int i = 0; i < kControlCount; i++)
            for (int vk : Binding_ParseKeys(Binding_Keys(i))) s_keys.push_back({ vk, kControls[i].bit });
        s_turnKeys = Binding_ParseKeys(Binding_Keys(kCameraDragControl));
        MouseCamera_SetKeys(s_turnKeys);
    }
    const uint64_t now = SDL_GetTicks();
    if (int code = MouseCamera_TakeClick())
    {
        s_clickBits = 0;
        for (auto& [vk, bit] : s_keys)
            if (vk == code && bit != BTN_CAMERA_DRAG) s_clickBits |= bit;
        s_clickUntil = now + kClickTapMs;
    }
    if (now < s_clickUntil) pad.buttons |= s_clickBits;
    UpdateTyping();
    // Esc also closes the settings overlay: the press that closed it must not reach the game
    // as - (pause), so Esc stays ignored until it is released
    static bool escLatch = false;
    if (Overlay_IsOpen()) escLatch = true;
    else if (escLatch && !Binding_Held(SDL_SCANCODE_ESCAPE)) escLatch = false;
    for (auto& [vk, bit] : s_keys)
        if (!IsMouseButton(vk) && KeyHeld(vk) && !(escLatch && vk == SDL_SCANCODE_ESCAPE) && (bit == BTN_CAMERA_DRAG || !IsTurnKey(vk)))
            pad.buttons |= bit;
    if (Key(SDL_SCANCODE_Q)) pad.triggerL = 255;
    if (Key(SDL_SCANCODE_E)) pad.triggerR = 255;
    auto axis = [](bool neg, bool pos) { return (int8_t)((pos ? kStickMax : 0) - (neg ? kStickMax : 0)); };
    int8_t kx = axis(Key(SDL_SCANCODE_A), Key(SDL_SCANCODE_D)), ky = axis(Key(SDL_SCANCODE_S), Key(SDL_SCANCODE_W));
    if (kx || ky) pad.stickX = kx, pad.stickY = ky;
    int8_t cx = axis(Key(SDL_SCANCODE_J), Key(SDL_SCANCODE_L)), cy = axis(Key(SDL_SCANCODE_K), Key(SDL_SCANCODE_I));
    if (cx || cy) pad.substickX = cx, pad.substickY = cy;

    SDL_Window* win = (SDL_Window*)Video_Window();
    float mx = 0, my = 0;
    int ww = 0, wh = 0;
    SDL_GetMouseState(&mx, &my);   // relative to the focused window
#ifdef __ANDROID__
    if (TouchControls_MouseIsTouch()) win = nullptr;   // SDL's mouse follows a finger
#endif
    if (win && SDL_GetWindowSize(win, &ww, &wh) && ww > 0 && wh > 0)
    {
        MousePos pt{ (int)mx, (int)my };
        struct { int right, bottom; } rc{ ww, wh };
        // pointer = KPAD's pos: -1..1 across the window (motion.cpp aims the sensor bar
        // dots so that KPAD computes it)
        bool inside = pt.x >= 0 && pt.y >= 0 && pt.x < rc.right && pt.y < rc.bottom;
        // while the mouse turns the camera the pointer stays put; afterwards the mouse is back
        // where it was, and the first position read only starts the tracking again
        if (MouseCamera_Dragging()) pt = { -1, -1 };
        if (inside && pt.x >= 0 && s_lastMouse.x >= 0 && (pt.x != s_lastMouse.x || pt.y != s_lastMouse.y))
        {
            // in the HUD's coordinates: +-1 at the edges of its 16:9 (4:3) picture, which leaves the
            // window's sides (bars, or the ultrawide picture's extra width) beyond +-1
            float u = (float)pt.x / rc.right, v = (float)pt.y / rc.bottom, sx = 1, sy = 1;
            Ultrawide_PointerScale(sx, sy);
            s_ptrX = (u * 2.0f - 1.0f) * sx;
            s_ptrY = (v * 2.0f - 1.0f) * sy;
            PointerUsed();
        }
        s_lastMouse = pt;
        if (inside)
            for (auto& [vk, bit] : s_keys)
                if (IsMouseButton(vk) && Binding_Held(vk) && (bit == BTN_CAMERA_DRAG || !IsTurnKey(vk)))
                {
                    pad.buttons |= bit;
                    PointerUsed();
                }
    }
    ptr.valid = true;   // the game window has focus; Input_Poll applies the idle timeout
}

// Moves a pointer by the right stick (substick) for dt seconds.
void MovePointer(const PadState& pad, float dt, float& s_ptrX, float& s_ptrY)
{
    float x = pad.substickX / 100.0f, y = -pad.substickY / 100.0f;
    // squared response: slow near the center for aiming, fast at the edge
    float m = std::sqrt(x * x + y * y);
    if (m < 0.01f) return;
    float k = std::min(m, 1.0f) * kPtrSpeed * dt;   // speed grows with deflection squared (k * x)
    s_ptrX = std::clamp(s_ptrX + x * k, kPtrMinX, kPtrMaxX);
    s_ptrY = std::clamp(s_ptrY + y * k, kPtrMinY, kPtrMaxY);
}

void Merge(PadState& into, const PadState& p)
{
    into.buttons |= p.buttons;
    if (p.stickX || p.stickY) into.stickX = p.stickX, into.stickY = p.stickY;
    if (p.substickX || p.substickY) into.substickX = p.substickX, into.substickY = p.substickY;
    into.triggerL = std::max(into.triggerL, p.triggerL);
    into.triggerR = std::max(into.triggerR, p.triggerR);
}

// DSU controller (dsu.cpp): buttons and sticks like a gamepad, gyro -> pointer, and its
// accelerometer for the Wii Remote (motion.cpp reads it with Input_RemoteAccel).
float s_dsuAccel[3] = { 0, 0, 1 };   // Wii Remote axes, g
bool s_dsuAccelOn = false;
float s_dsuUp = 1.0f;                 // low-passed vertical axis: servers disagree on its sign

int8_t DsuStick(float v) { return (int8_t)std::lround(std::clamp(v, -1.0f, 1.0f) * kStickMax); }

void ApplyDsu(PadState& pad)
{
    s_dsuAccelOn = false;
    DsuState d;
    if (!g_config.dsuEnabled || !Dsu_Read(d)) return;
    if (g_config.dsuButtons)
    {
        PadState q{};
        for (int i = 0; i < kControlCount; i++)
            if (uint32_t bit = Dsu_ButtonFromName(Binding_Pad(i)); bit && (d.pad & bit)) q.buttons |= kControls[i].bit;
        // sticks with a radial deadzone, as gamepads
        auto stick = [](float x, float y, int8_t& ox, int8_t& oy) {
            float m = std::sqrt(x * x + y * y);
            if (m < 0.15f) { ox = oy = 0; return; }
            float s = std::min(1.0f, (m - 0.15f) / 0.85f) / m;
            ox = DsuStick(x * s);
            oy = DsuStick(y * s);
        };
        // the protocol has up positive; some apps send down positive
        const float flip = g_config.dsuInvertY ? -1.0f : 1.0f;
        stick(d.lx, d.ly * flip, q.stickX, q.stickY);
        stick(d.rx, d.ry * flip, q.substickX, q.substickY);
        q.triggerL = (uint8_t)std::lround(d.l2 * 255);
        q.triggerR = (uint8_t)std::lround(d.r2 * 255);
        if ((q.buttons & (BTN_MINUS | BTN_PLUS)) == (BTN_MINUS | BTN_PLUS)) q.buttons = (q.buttons & ~(BTN_MINUS | BTN_PLUS)) | BTN_HOME;
        Merge(pad, q);
    }
    float yaw = 0, pitch = 0;
    Dsu_TakeRotation(yaw, pitch);   // every sample since the last poll
    if (g_config.dsuPointer)
    {
        if (d.touchClick) { s_ptrX = 0; s_ptrY = 0; PointerUsed(); }   // touchpad button recenters
        // turning left (yaw +) moves the pointer left, tilting up (pitch +) moves it up;
        // 100% speed: 40 degrees across the window
        float k = 2.0f / 40.0f * std::clamp(g_config.dsuPointerSpeed, 10, 400) / 100.0f;
        if (yaw != 0.0f || pitch != 0.0f)
        {
            s_ptrX = std::clamp(s_ptrX - yaw * k, kPtrMinX, kPtrMaxX);
            s_ptrY = std::clamp(s_ptrY - pitch * k, kPtrMinY, kPtrMaxY);
            PointerUsed();
        }
    }
    if (g_config.dsuMotion)
    {
        // DSU: x right, y up, z towards the player. Wii Remote (motion.cpp): x, y along the
        // remote, z up; held level it reads +1 g on z.
        float up = d.accel[1];
        s_dsuUp = s_dsuUp * 0.98f + up * 0.02f;
        float sgn = s_dsuUp < 0.0f ? -1.0f : 1.0f;
        s_dsuAccel[0] = d.accel[0] * sgn;
        s_dsuAccel[1] = -d.accel[2] * sgn;
        s_dsuAccel[2] = d.accel[1] * sgn;
        s_dsuAccelOn = true;
    }
    static const bool trace = getenv("BKR_DSU_TRACE") != nullptr;   // test aid
    static uint64_t lastTrace = 0;
    if (trace && SDL_GetTicks() - lastTrace >= 500)
    {
        lastTrace = SDL_GetTicks();
        LOG_INFO("DSU: buttons {:04x} pad {:x} stick {},{} gyro {:.1f},{:.1f},{:.1f} accel {:.2f},{:.2f},{:.2f} pointer {:.2f},{:.2f}",
                 d.pad, pad.buttons, pad.stickX, pad.stickY, d.gyro[0], d.gyro[1], d.gyro[2], d.accel[0], d.accel[1], d.accel[2],
                 s_ptrX, s_ptrY);
    }
}

// A real Wii Remote (wiimote_real.cpp): its buttons and the Nunchuk's stick join the other
// controls; its IR dots and accelerometers go to motion.cpp through Input_RealRemote.
RealRemoteState s_real{};
bool s_realOn = false;
bool RealRemoteAllowed() { return !Scripted() || getenv("BKR_FAKE_WIIMOTE"); }   // the test remote works in scripts

void ApplyRealRemote(PadState& pad)
{
    s_realOn = false;
    if (!g_config.realRemote || !RealRemoteAllowed() || !RealRemote_Get(s_real)) return;
    s_realOn = true;
    static const struct { uint16_t wii; uint32_t btn; } kMap[] = {
        { 0x0800, BTN_A }, { 0x0400, BTN_B }, { 0x0200, BTN_1 }, { 0x0100, BTN_2 }, { 0x0010, BTN_PLUS },
        { 0x1000, BTN_MINUS }, { 0x8000, BTN_HOME }, { 0x2000, BTN_Z }, { 0x4000, BTN_C },
        { 0x0001, BTN_LEFT }, { 0x0002, BTN_RIGHT }, { 0x0004, BTN_DOWN }, { 0x0008, BTN_UP },
    };
    PadState q{};
    for (auto& m : kMap)
        if (s_real.buttons & m.wii) q.buttons |= m.btn;
    if (s_real.nunchuk)
    {
        // a small deadzone, so a resting stick does not hold back the keyboard's
        float x = s_real.stick[0], y = s_real.stick[1];
        if (std::sqrt(x * x + y * y) >= 0.08f)
        {
            q.stickX = (int8_t)std::lround(std::clamp(x, -1.0f, 1.0f) * kStickMax);
            q.stickY = (int8_t)std::lround(std::clamp(y, -1.0f, 1.0f) * kStickMax);
        }
    }
    Merge(pad, q);
    static const bool trace = getenv("BKR_WIIMOTE_TRACE") != nullptr;   // test aid
    static uint64_t lastTrace = 0;
    if (trace && SDL_GetTicks() - lastTrace >= 500)
    {
        lastTrace = SDL_GetTicks();
        auto dot = [](const RealRemoteState::Dot& d) { return d.seen ? std::format("{},{}", d.x, d.y) : std::string("-"); };
        LOG_INFO("Wii Remote: buttons {:04x} acc {:.2f},{:.2f},{:.2f} dots {} {} {} {} nunchuk {} stick {:.2f},{:.2f} acc {:.2f},{:.2f},{:.2f}",
                 s_real.buttons, s_real.acc[0], s_real.acc[1], s_real.acc[2], dot(s_real.dots[0]), dot(s_real.dots[1]),
                 dot(s_real.dots[2]), dot(s_real.dots[3]), s_real.nunchuk, s_real.stick[0], s_real.stick[1], s_real.nunAcc[0],
                 s_real.nunAcc[1], s_real.nunAcc[2]);
    }
}

}   // namespace

void Input_Init()
{
    std::lock_guard lk(s_lock);
    if (s_inited) return;
    s_inited = true;
    // gamepads are set up with the window (gx/video.cpp)
}

void Input_Poll()
{
    std::lock_guard lk(s_lock);
    uint64_t now = SDL_GetTicks();
    if (s_lastPoll == now) return;
    s_lastPoll = now;
    PadState pad{};
    PointerState ptr{};
    if (Scripted())
    {
        // scripts step in whole frames: the right stick moves the pointer by 1/60 s per poll
        // that sees a new frame
        static uint32_t lastFrame = 0;
        if (s_frame.load() != lastFrame)
        {
            lastFrame = s_frame.load();
            if (s_scriptPad.substickX || s_scriptPad.substickY)
            {
                s_scriptPointer.valid = true;
                MovePointer(s_scriptPad, 1.0f / 60, s_scriptPointer.x, s_scriptPointer.y);
            }
        }
        pad = s_scriptPad;
        pad.substickX = pad.substickY = 0;
        ptr = s_scriptPointer;
        ApplyRealRemote(pad);   // only the simulated test remote
    }
    else
    {
        static uint64_t last = now;
        float dt = std::min(0.1f, (now - last) / 1000.0f);
        last = now;
        ReadKeyboardMouse(pad, ptr);
        PadState g{};
        if (Gamepad_Read(g)) Merge(pad, g);
#ifdef __ANDROID__
        // a gamepad in use hides the touch controls until the next touch
        if (g.buttons || g.stickX || g.stickY || g.substickX || g.substickY || g.triggerL >= 64 || g.triggerR >= 64)
            TouchControls_GamepadUsed();
        TouchInput touch;
        if (Video_HasFocus() && TouchControls_Read(touch))
        {
            Merge(pad, touch.pad);
            if (touch.pointer)
            {
                // the same window-to-pointer conversion as for the mouse
                float sx = 1, sy = 1;
                Ultrawide_PointerScale(sx, sy);
                s_ptrX = (touch.u * 2.0f - 1.0f) * sx;
                s_ptrY = (touch.v * 2.0f - 1.0f) * sy;
                PointerUsed();
            }
        }
#endif
        // the simulated test remote works in the background too, so tests can run while the
        // PC is used for something else
        static const bool fakeRemote = getenv("BKR_FAKE_WIIMOTE") != nullptr;
        if (Video_HasFocus()) ApplyDsu(pad);
        else s_dsuAccelOn = false;
        if (Video_HasFocus() || fakeRemote) ApplyRealRemote(pad);
        else s_realOn = false;
        // the Wii game has no C-stick: the right stick is the pointer
        if (ptr.valid && (pad.substickX || pad.substickY))
        {
            // a pointer that was away comes back where it left
            MovePointer(pad, dt, s_ptrX, s_ptrY);
            PointerUsed();
        }
        pad.substickX = pad.substickY = 0;
        // Quick Start (kernel/quick_start.cpp): A for the strap and title screens, 100 ms on / 100 ms off
        bool QuickStart_TapsActive();
        if (QuickStart_TapsActive() && (now / 100) % 2 == 0) pad.buttons |= BTN_A;
        ptr.x = s_ptrX;
        ptr.y = s_ptrY;
        ptr.valid = ptr.valid && s_ptrEver && now - s_ptrUsed < kPointerIdleMs;
    }
    // The game does not get HOME. HOME opens the quit prompt. Reset is the button of the console,
    // not of the Wii Remote. Screenshot is a function of this program.
    static uint32_t prevSystem = 0;
    uint32_t system = pad.buttons & (BTN_HOME | BTN_RESET | BTN_SCREENSHOT);
    uint32_t pressed = system & ~prevSystem;
    prevSystem = system;
    pad.buttons &= ~(BTN_HOME | BTN_RESET | BTN_SCREENSHOT | BTN_CAMERA_DRAG);
    // the game picture without the overlay, so it works with the settings open too (but not
    // while a binding waits for its key: that press is for the binding)
    if ((pressed & BTN_SCREENSHOT) && !SettingsUI_CapturingKey()) Video_RequestScreenshot();
    // HOME again while the quit prompt is up keeps playing (one place for HOME presses, so
    // the press that opens the prompt can never also close it)
    if ((pressed & BTN_HOME) && Overlay_KeepPlaying())
        pressed &= ~BTN_HOME;
    if (!Overlay_IsOpen())
    {
        if (pressed & BTN_HOME) Overlay_AskQuit();
        if (pressed & BTN_RESET) Console_PressReset();
    }
    // While the settings or the quit prompt are open, they get the input. The game gets a button
    // that closed them only after the player releases it.
    static uint32_t heldThroughOverlay = 0;
    if (!Scripted() && Overlay_IsOpen())
    {
        heldThroughOverlay = pad.buttons;
        pad = {};
        ptr.valid = false;
        s_realOn = false;
    }
    else
    {
        heldThroughOverlay &= pad.buttons;
        pad.buttons &= ~heldThroughOverlay;
    }
    pad.connected = true;   // the port always has a controller, so the game never asks for one
    s_pad = pad;
    s_pointer = ptr;
}

bool Input_RemoteAccel(float out[3])
{
    std::lock_guard lk(s_lock);
    if (s_realOn)
    {
        for (int i = 0; i < 3; i++) out[i] = s_real.acc[i];
        return true;
    }
    if (!s_dsuAccelOn || Scripted()) return false;
    for (int i = 0; i < 3; i++) out[i] = s_dsuAccel[i];
    return true;
}

bool Input_NunchukAccel(float out[3])
{
    std::lock_guard lk(s_lock);
    if (!s_realOn || !s_real.nunchuk) return false;
    for (int i = 0; i < 3; i++) out[i] = s_real.nunAcc[i];
    return true;
}

bool Input_RealRemote(RealRemoteState& out)
{
    std::lock_guard lk(s_lock);
    if (!s_realOn) return false;
    out = s_real;
    return true;
}

PadState Input_Pad()
{
    std::lock_guard lk(s_lock);
    return s_pad;
}

PointerState Input_Pointer()
{
    std::lock_guard lk(s_lock);
    return s_pointer;
}

void Input_SetRumble(bool on)
{
    // never during scripted runs, and only while the game window is in front
    bool allowed = on && g_config.rumble && !Scripted() && Video_HasFocus();
    Gamepad_Rumble(allowed);
    RealRemote_SetRumble(allowed);
}

void Input_StopRumble()
{
    Gamepad_Rumble(false);
    RealRemote_SetRumble(false);
}

void Input_LoadScript(const char* path)
{
    FILE* f = fopen(path, "r");
    if (!f) FATAL("cannot open input script {}", path);
    char line[512];
    int n = 0;
    while (fgets(line, sizeof(line), f))
    {
        n++;
        if (char* c = strchr(line, '#')) *c = 0;
        std::vector<std::string> words;
        for (char* t = strtok(line, " \t\r\n"); t; t = strtok(nullptr, " \t\r\n")) words.push_back(t);
        if (words.empty()) continue;
        if (words.size() < 2) FATAL("{}:{}: expected <frame> <action> [args]", path, n);
        ScriptEvent e{ (uint32_t)strtoul(words[0].c_str(), nullptr, 10), words[1], { words.begin() + 2, words.end() } };
        s_script.push_back(std::move(e));
    }
    fclose(f);
    std::stable_sort(s_script.begin(), s_script.end(), [](auto& a, auto& b) { return a.frame < b.frame; });
    s_scripted = true;
    LOG_INFO("input script {}: {} events", path, s_script.size());
}

// Live control (input/control.cpp, --control <port>): queues one script line at the
// current field, or N fields later with a leading "+N". Returns the field it runs at.
uint32_t Input_Inject(const std::string& line)
{
    std::vector<std::string> words;
    size_t i = 0;
    while (i < line.size())
    {
        while (i < line.size() && isspace((unsigned char)line[i])) i++;
        size_t j = i;
        while (j < line.size() && !isspace((unsigned char)line[j])) j++;
        if (j > i) words.push_back(line.substr(i, j - i));
        i = j;
    }
    if (words.empty()) return 0;
    uint32_t delay = 1;
    if (words[0][0] == '+')
    {
        delay = (uint32_t)strtoul(words[0].c_str() + 1, nullptr, 10);
        words.erase(words.begin());
        if (words.empty()) return 0;
    }
    std::lock_guard lk(s_lock);
    ScriptEvent e{ s_frame.load() + delay, words[0], { words.begin() + 1, words.end() } };
    uint32_t at = e.frame;
    auto pos = std::upper_bound(s_script.begin() + s_scriptPos, s_script.end(), e,
                                [](auto& a, auto& b) { return a.frame < b.frame; });
    s_script.insert(pos, std::move(e));
    s_scripted = true;
    return at;
}

uint32_t Input_Field() { return s_frame.load(); }

bool Input_ScriptActive() { return Scripted(); }

void Input_ReloadBindings()
{
    {
        std::lock_guard lk(s_lock);
        s_keysReload = true;
    }
    Gamepad_ReloadBindings();
}

static void Quit()
{
    LOG_INFO("script: quit at frame {}", s_frame.load());
    fflush(nullptr);
    _Exit(0);
}

void Input_OnField()
{
    uint32_t frame = ++s_frame;
    if (Tas_Active())
    {
        std::lock_guard lk(s_lock);
        Tas_OnField(s_scriptPad, s_scriptPointer);
        return;
    }
    if (!s_scripted) return;
    std::lock_guard lk(s_lock);
    RunScript();
    // nothing presented for two seconds: do not wait for a frame to quit on
    if (s_quitPending && frame - s_quitField > 120) Quit();
}

bool Input_ShotPending()
{
    if (!s_scripted) return false;
    std::lock_guard lk(s_lock);
    return !s_pendingShots.empty();
}

void Input_OnPresent(void (*save)(const char* path))
{
    Tas_OnPresent(save);
    if (!s_scripted) return;
    std::lock_guard lk(s_lock);
    for (auto& path : s_pendingShots)
    {
        save(path.c_str());
        LOG_INFO("script: frame {} saved {}", s_frame.load(), path);
    }
    s_pendingShots.clear();
    if (s_quitPending) Quit();
}
