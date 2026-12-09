// Wii Remote + Nunchuk motion data made from the PC's controls. Adapted from
// BlackKnightRecomp's runtime/input/motion.cpp (same author as CastawayRecomp, GPL-2.0),
// on top of this runtime's input layer (input.cpp) in place of its own gamepad code.
//
// MySims Agents reads everything through KPAD: the pointer is
// KPAD's pos, computed from the IR camera's view of the sensor bar; movement is the Nunchuk
// stick; motion gestures come from the accelerometers. So the pointer is sent as two sensor
// bar dots, and the triggers (keyboard Q / E) shake the Nunchuk / the Wii Remote.
//
// Accelerometer convention (raw WPAD counts, kMotionGravity per g): the remote held level,
// pointing at the screen with its buttons up, reads (0, 0, +1 g); so does the Nunchuk.
#include "motion.h"
#include "input.h"
#include "wiimote_real.h"
#include "../kernel/memory.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr int G = kMotionGravity;
constexpr float kPi = 3.14159265f;

// An out-and-back acceleration pulse: a positive lobe, then a smaller negative one, so the
// game's motion detection sees a shake and the averaged velocity returns to zero.
struct Pulse
{
    float t = -1.0f;   // seconds since the start, < 0 = idle
    float dur = 0.0f;
    float ax = 0, ay = 0, az = 0;   // peak acceleration (g)
};

void Start(Pulse& p, float ax, float ay, float az, float dur)
{
    p = { 0.0f, dur, ax, ay, az };
}

float Shape(const Pulse& p)
{
    if (p.t < 0.0f || p.t > p.dur) return 0.0f;
    float u = p.t / p.dur;
    if (u < 0.6f) return std::sin(u / 0.6f * kPi);
    return -0.6f * std::sin((u - 0.6f) / 0.4f * kPi);
}

void Advance(Pulse& p, float dt)
{
    if (p.t < 0.0f) return;
    p.t += dt;
    if (p.t > p.dur) p.t = -1.0f;
}

// A held trigger keeps shaking: one stroke every kStroke seconds, alternating direction.
constexpr float kStroke = 0.2f;
constexpr uint8_t kTriggerOn = 128;
struct Shaker
{
    Pulse pulse;
    float held = 0.0f;
    int dir = 1;
};

void StepShaker(Shaker& s, bool on, float dt, float peak)
{
    if (on)
    {
        if (s.held == 0.0f || (s.held >= kStroke && s.pulse.t < 0.0f))
        {
            s.held = 0.0f;
            s.dir = -s.dir;
            Start(s.pulse, peak * s.dir, peak * 0.5f * s.dir, 0.0f, kStroke * 0.9f);
        }
        s.held += dt;
    }
    else
        s.held = 0.0f;
    Advance(s.pulse, dt);
}

Shaker s_remote, s_nunchuk;

int16_t Clamp(float v, int lim) { return (int16_t)std::clamp((int)std::lround(v), -lim, lim); }
}   // namespace

bool Motion_RealDotsSeen(const RealRemoteState& r)
{
    for (const auto& d : r.dots)
        if (d.seen) return true;
    return false;
}

void Motion_Step(float dt)
{
    PadState p = Input_Pad();
    StepShaker(s_remote, p.triggerR >= kTriggerOn, dt, 3.0f);
    StepShaker(s_nunchuk, p.triggerL >= kTriggerOn, dt, 2.5f);
}

// WPADStatus: u16 button; s16 acc x, y, z; DPDObject obj[4] (s16 x, y; u16 size; u8 traceId;
// pad); u8 dev; s8 err
void Motion_WriteRemote(uint32_t st, bool dpd)
{
    float k = Shape(s_remote.pulse);
    float base[3] = { 0.0f, 0.0f, 1.0f };   // held level; a real remote or a DSU controller gives the real one
    Input_RemoteAccel(base);
    Write16(st + 2, (uint16_t)Clamp((base[0] + s_remote.pulse.ax * k) * G, 511));
    Write16(st + 4, (uint16_t)Clamp((base[1] + s_remote.pulse.ay * k) * G, 511));
    Write16(st + 6, (uint16_t)Clamp((base[2] + s_remote.pulse.az * k) * G, 511));

    // IR: the camera (1024 x 768) sees the sensor bar move opposite to where the remote
    // points. The pointer is KPAD's pos (-1..1 across the window, input.h); u, v are window
    // fractions. Dot spacing 360 keeps KPAD's distance estimate in the range games accept,
    // and the factors map the window onto pos -1..1 (Black Knight's). The vertical centre is
    // this game's: with Black Knight's 486 (its KPAD, sensor bar above) MySims Agents' KPAD
    // put pos.y 0.925 too high at every height (measured on the main menu, scale 0.99), so
    // the centre moves up by 0.925 / (0.8 / 180.8) = 209 camera rows.
    // A real Wii Remote that sees the sensor bar sends its own dots; otherwise the PC's
    // pointer makes them. The camera reports y the other way up from WPAD's dots: the SDK's
    // WPAD (its HID parser) stores 767 - y, and so does this (passed unflipped, pointing up
    // moved the pointer down). x is the same in both.
    RealRemoteState real;
    if (dpd && Input_RealRemote(real) && Motion_RealDotsSeen(real))
    {
        for (int i = 0; i < 4; i++)
        {
            uint32_t o = st + 8 + i * 8;
            const RealRemoteState::Dot& d = real.dots[i];
            Write16(o + 0, d.seen ? d.x : 0x3FF);
            Write16(o + 2, d.seen ? (uint16_t)(767 - std::min<int>(d.y, 767)) : 0x3FF);
            Write16(o + 4, d.seen ? 3 : 0);   // basic IR mode has no size
            Write8(o + 6, (uint8_t)i);
        }
        return;
    }
    PointerState ptr = Input_Pointer();
    bool dots = dpd && ptr.valid;
    float u = 0.5f + 0.5f * ptr.x, v = 0.5f + 0.5f * ptr.y;
    int cx = (int)(512 + (0.5f - u) * 460.0f);
    int cy = (int)(277 + (0.5f - v) * 452.0f);
    for (int i = 0; i < 4; i++)
    {
        uint32_t o = st + 8 + i * 8;
        if (dots && i < 2)
        {
            Write16(o + 0, (uint16_t)std::clamp(cx + (i ? 180 : -180), 0, 1023));
            Write16(o + 2, (uint16_t)std::clamp(cy, 0, 767));
            Write16(o + 4, 3);
            Write8(o + 6, (uint8_t)i);
        }
        else
        {
            Write16(o + 0, 0x3FF);   // no object
            Write16(o + 2, 0x3FF);
        }
    }
}

// WPADFSStatus (after WPADStatus at +42): s16 fsAcc x, y, z; s8 fsStick x, y
void Motion_WriteNunchuk(uint32_t st)
{
    PadState p = Input_Pad();
    float k = Shape(s_nunchuk.pulse);
    float base[3] = { 0.0f, 0.0f, 1.0f };   // held level; a real Nunchuk gives its own
    Input_NunchukAccel(base);
    Write16(st + 42, (uint16_t)Clamp((base[0] + s_nunchuk.pulse.ax * k) * G, 511));
    Write16(st + 44, (uint16_t)Clamp((base[1] + s_nunchuk.pulse.ay * k) * G, 511));
    Write16(st + 46, (uint16_t)Clamp((base[2] + s_nunchuk.pulse.az * k) * G, 511));
    // the stick in the same -100..100 range as a real Nunchuk's gate
    Write8(st + 48, (uint8_t)(int8_t)std::clamp((int)p.stickX, -127, 127));
    Write8(st + 49, (uint8_t)(int8_t)std::clamp((int)p.stickY, -127, 127));
}
