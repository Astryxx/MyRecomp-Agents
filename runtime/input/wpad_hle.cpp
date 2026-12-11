// Wii Remote library (WPAD) replaced at the API level: one Wii Remote with a Nunchuk is
// always connected on channel 0. KPAD still runs recompiled on top of it.
//
// MySims Agents reads only the Wii Remote and Nunchuk, all through KPAD: the buttons come
// from the PC's controls (input.cpp), the pointer is sent as sensor bar dots and the
// Nunchuk stick and shakes as Nunchuk/accelerometer data (motion.cpp). A real Wii Remote
// (wiimote_real.cpp) feeds the same channel: its buttons, dots, accelerometers, Nunchuk,
// battery and rumble. Speaker, sync and LED requests are accepted and ignored.
#include "input.h"
#include "motion.h"
#include "wiimote_real.h"
#include "../config.h"
#include "../cpu/cpu.h"
#include "../game_addrs.h"
#include "../kernel/memory.h"
#include "../log.h"

#include <algorithm>


extern "C" uint32_t g_cfgFrameRate;   // 30, 60 or 120 (cpu.cpp, set in main.cpp)

namespace
{
constexpr int kChannels = 4;
constexpr int kRemote = 0;   // the connected channel

constexpr int32_t WPAD_ERR_NONE = 0, WPAD_ERR_NO_CONTROLLER = -1;
constexpr uint32_t WPAD_STATE_SETUP = 3;
constexpr uint32_t WPAD_DEV_FREESTYLE = 1, WPAD_DEV_NOT_FOUND = 253;   // FREESTYLE: with a Nunchuk
constexpr uint16_t WPAD_BUTTON_B = 0x0400, WPAD_BUTTON_A = 0x0800;

struct Channel
{
    uint32_t samplingCb = 0;
    uint32_t connectCb = 0;
    uint32_t extensionCb = 0;
    uint32_t format = 0;
    bool dpd = false;
    bool connReported = false;   // connect callback told "connected"
    bool extReported = false;    // extension callback told "Nunchuk"
    uint64_t lastSampleTb = 0;   // timebase of the last sample handed to KPAD
};
Channel s_chan[kChannels];
bool s_motorEnabled = true;
uint8_t s_speakerVolume = 0x40;

bool Connected(uint32_t chan) { return chan == kRemote; }

// Calls a guest function with up to three arguments; the caller's registers are kept.
void GuestCall(PPCContext& ctx, uint8_t* base, uint32_t fn, uint32_t a0, uint32_t a1 = 0, uint32_t a2 = 0)
{
    if (!fn) return;
    PPCContext saved = ctx;
    ctx.r[3] = a0;
    ctx.r[4] = a1;
    ctx.r[5] = a2;
    PPC_CALL_INDIRECT(fn);
    ctx = saved;
}

// WPAD button bits of the Wii Remote and the Nunchuk (C, Z)
uint16_t RemoteButtons()
{
    static const struct { uint32_t btn; uint16_t wii; } kMap[] = {
        { BTN_A, 0x0800 }, { BTN_B, 0x0400 }, { BTN_1, 0x0200 }, { BTN_2, 0x0100 }, { BTN_PLUS, 0x0010 },
        { BTN_MINUS, 0x1000 }, { BTN_HOME, 0x8000 }, { BTN_Z, 0x2000 }, { BTN_C, 0x4000 },
        { BTN_LEFT, 0x0001 }, { BTN_RIGHT, 0x0002 }, { BTN_DOWN, 0x0004 }, { BTN_UP, 0x0008 },
    };
    uint32_t pad = Input_Pad().buttons;
    uint16_t wii = 0;
    for (auto& m : kMap)
        if (pad & m.btn) wii |= m.wii;
    return wii;
}

uint32_t SetCallback(uint32_t& slot, uint32_t cb)
{
    uint32_t old = slot;
    slot = cb;
    return old;
}
}   // namespace

PPC_OVERRIDE(WPADInit) { Input_Init(); }
PPC_OVERRIDE(WPADGetStatus) { ctx.r[3] = WPAD_STATE_SETUP; }

// s32 WPADProbe(s32 chan, u32* type)
PPC_OVERRIDE(WPADProbe)
{
    uint32_t chan = ctx.r[3], type = ctx.r[4];
    bool on = chan < kChannels && Connected(chan);
    if (type) Write32(type, on ? WPAD_DEV_FREESTYLE : WPAD_DEV_NOT_FOUND);
    ctx.r[3] = (uint32_t)(on ? WPAD_ERR_NONE : WPAD_ERR_NO_CONTROLLER);
}

// callback setters return the previous callback
PPC_OVERRIDE(WPADSetSamplingCallback) { ctx.r[3] = ctx.r[3] < kChannels ? SetCallback(s_chan[ctx.r[3]].samplingCb, ctx.r[4]) : 0; }
PPC_OVERRIDE(WPADSetConnectCallback) { ctx.r[3] = ctx.r[3] < kChannels ? SetCallback(s_chan[ctx.r[3]].connectCb, ctx.r[4]) : 0; }
PPC_OVERRIDE(WPADSetExtensionCallback)
{
    LOG_DEBUG("WPAD: channel {} extension callback {:08x}", ctx.r[3], ctx.r[4]);
    ctx.r[3] = ctx.r[3] < kChannels ? SetCallback(s_chan[ctx.r[3]].extensionCb, ctx.r[4]) : 0;
}

// s32 WPADSetDataFormat(s32 chan, u32 format), u32 WPADGetDataFormat(s32 chan)
PPC_OVERRIDE(WPADSetDataFormat)
{
    LOG_DEBUG("WPAD: channel {} data format {}", ctx.r[3], ctx.r[4]);
    if (ctx.r[3] < kChannels) s_chan[ctx.r[3]].format = ctx.r[4];
    ctx.r[3] = WPAD_ERR_NONE;
}
PPC_OVERRIDE(WPADGetDataFormat) { ctx.r[3] = ctx.r[3] < kChannels ? s_chan[ctx.r[3]].format : 0; }

// void WPADRead(s32 chan, WPADStatus* status). WPADStatus: u16 button; s16 acc x, y, z;
// DPDObject obj[4] (s16 x, y; u16 size; u8 traceId; pad); u8 dev; s8 err. The Nunchuk
// formats (3..5) append s16 fsAcc x, y, z and s8 fsStick x, y.
PPC_OVERRIDE(WPADRead)
{
    uint32_t chan = ctx.r[3], s = ctx.r[4];
    if (chan >= kChannels || !s) return;
    uint32_t fmt = s_chan[chan].format;
    uint32_t size = fmt >= 3 && fmt <= 5 ? 50 : 42;
    memset(GuestPtr(s), 0, size);
    if (!Connected(chan))
    {
        Write8(s + 40, (uint8_t)WPAD_DEV_NOT_FOUND);
        Write8(s + 41, (uint8_t)WPAD_ERR_NO_CONTROLLER);
        return;
    }
    Write16(s + 0, RemoteButtons());
    Motion_WriteRemote(s, s_chan[chan].dpd);
    Write8(s + 40, (uint8_t)WPAD_DEV_FREESTYLE);
    Write8(s + 41, (uint8_t)WPAD_ERR_NONE);
    if (size == 50) Motion_WriteNunchuk(s);
}

// s32 WPADControlDpd(s32 chan, u32 command, WPADCallback cb), BOOL WPADIsDpdEnabled(s32 chan)
PPC_OVERRIDE(WPADControlDpd)
{
    uint32_t chan = ctx.r[3], cb = ctx.r[5];
    if (chan < kChannels) s_chan[chan].dpd = ctx.r[4] != 0;
    int32_t res = chan < kChannels && Connected(chan) ? WPAD_ERR_NONE : WPAD_ERR_NO_CONTROLLER;
    GuestCall(ctx, base, cb, chan, (uint32_t)res);
    ctx.r[3] = (uint32_t)res;
}
PPC_OVERRIDE(WPADIsDpdEnabled) { ctx.r[3] = ctx.r[3] < kChannels && s_chan[ctx.r[3]].dpd; }
// 1: above the screen. 0: below. The dots of a real remote come from the real sensor bar, so KPAD
// needs its position (config.ini [WiiRemote] sensor_bar). The dots from motion.cpp are calibrated
// for "above". KPAD calls this function for each sample.
PPC_OVERRIDE(WPADGetSensorBarPosition)
{
    RealRemoteState r;
    bool real = Input_RealRemote(r) && Motion_RealDotsSeen(r);
    ctx.r[3] = real ? (g_config.sensorBarAbove ? 1 : 0) : 1;
}
PPC_OVERRIDE(WPADGetDpdSensitivity) { ctx.r[3] = 3; }

// void WPADGetAccGravityUnit(s32 chan, u32 type, WPADAcc* acc): s16 x, y, z
PPC_OVERRIDE(WPADGetAccGravityUnit)
{
    uint32_t acc = ctx.r[5];
    if (!acc) return;
    Write16(acc + 0, kMotionGravity);
    Write16(acc + 2, kMotionGravity);
    Write16(acc + 4, kMotionGravity);
}

// void WPADControlMotor(s32 chan, u32 command: 0 stop, 1 rumble), void WPADEnableMotor(BOOL),
// BOOL WPADIsMotorEnabled(void). The remote's rumble goes to the gamepad.
PPC_OVERRIDE(WPADControlMotor)
{
    if (ctx.r[3] == kRemote) Input_SetRumble(s_motorEnabled && ctx.r[4] == 1);
}
PPC_OVERRIDE(WPADEnableMotor)
{
    s_motorEnabled = ctx.r[3] != 0;
    if (!s_motorEnabled) Input_SetRumble(false);
}
PPC_OVERRIDE(WPADIsMotorEnabled) { ctx.r[3] = s_motorEnabled; }

// s32 WPADGetInfoAsync(s32 chan, WPADInfo* info, WPADCallback cb). WPADInfo: BOOL dpd,
// speaker, attach, lowBat, nearempty; u8 battery, led, protocol, firmware.
PPC_OVERRIDE(WPADGetInfoAsync)
{
    uint32_t chan = ctx.r[3], info = ctx.r[4], cb = ctx.r[5];
    if (chan >= kChannels || !Connected(chan))
    {
        ctx.r[3] = (uint32_t)WPAD_ERR_NO_CONTROLLER;
        return;
    }
    if (info)
    {
        memset(GuestPtr(info), 0, 24);
        Write32(info + 0, s_chan[chan].dpd);
        Write32(info + 8, 1);      // extension (the Nunchuk) attached
        // battery level 0..4: a real remote's (its status reports 0..0xC8), else full
        RealRemoteState r;
        uint8_t level = Input_RealRemote(r) ? (uint8_t)std::min(4, r.battery / 0x30) : 4;
        Write32(info + 12, level <= 1);   // low battery
        Write8(info + 20, level);
        Write8(info + 21, 1 << chan);   // player LED
    }
    GuestCall(ctx, base, cb, chan, (uint32_t)WPAD_ERR_NONE);
    ctx.r[3] = WPAD_ERR_NONE;
}

PPC_OVERRIDE(WPADDisconnect) {}
PPC_OVERRIDE(WPADGetRadioSensitivity) { ctx.r[3] = 100; }
PPC_OVERRIDE(WPADSaveConfig) { ctx.r[3] = 1; }
PPC_OVERRIDE(WPADControlLed) { GuestCall(ctx, base, ctx.r[5], ctx.r[3], WPAD_ERR_NONE); ctx.r[3] = WPAD_ERR_NONE; }

// Speaker: no sound is sent to the remote
PPC_OVERRIDE(WPADCanSendStreamData) { ctx.r[3] = 0; }
PPC_OVERRIDE(WPADSendStreamData) { ctx.r[3] = WPAD_ERR_NONE; }
PPC_OVERRIDE(WPADIsSpeakerEnabled) { ctx.r[3] = 0; }
PPC_OVERRIDE(WPADControlSpeaker) { GuestCall(ctx, base, ctx.r[5], ctx.r[3], WPAD_ERR_NONE); ctx.r[3] = WPAD_ERR_NONE; }
PPC_OVERRIDE(WPADGetSpeakerVolume) { ctx.r[3] = s_speakerVolume; }
PPC_OVERRIDE(WPADSetSpeakerVolume) { s_speakerVolume = (uint8_t)ctx.r[3]; }

// Pairing (the HOME menu's SYNC handling): nothing to pair
PPC_OVERRIDE(WPADSetSimpleSyncCallback) { ctx.r[3] = 0; }
PPC_OVERRIDE(WPADStartFastSimpleSync) { ctx.r[3] = 0; }
PPC_OVERRIDE(WPADStopSimpleSync) { ctx.r[3] = 0; }

// s32 KPADRead(s32 chan, KPADStatus* samples, u32 length). The game calls it one time for each
// frame (GameInputUpdate).
//
// On hardware, WPAD gives KPAD a sample each 5 ms through the sampling callback. This override
// delivers all samples that are due, to a maximum of 16 (the buffer of KPAD). Thus shakes and the
// averaged acceleration are the same as with a real remote. Scripted runs get one sample for each
// read, so that the speed of the PC does not change the result. The first read tells KPAD that the
// remote is connected and has a Nunchuk. KPAD then selects the Nunchuk data format in its
// extension callback.
PPC_OVERRIDE(KPADRead)
{
    uint32_t chan = ctx.r[3];
    if (chan < kChannels && Connected(chan))
    {
        Channel& ch = s_chan[chan];
        Input_Poll();
        if (ch.connectCb && !ch.connReported)
        {
            ch.connReported = true;
            GuestCall(ctx, base, ch.connectCb, chan, WPAD_ERR_NONE);
        }
        if (ch.extensionCb && !ch.extReported)
        {
            ch.extReported = true;
            LOG_INFO("WPAD: reporting a Nunchuk on channel {}", chan);
            GuestCall(ctx, base, ch.extensionCb, chan, WPAD_DEV_FREESTYLE);
        }
        if (Input_ScriptActive())
        {
            Motion_Step(1.0f / g_cfgFrameRate);   // the game reads once per frame
            GuestCall(ctx, base, ch.samplingCb, chan);
        }
        else
        {
            constexpr uint64_t kPeriod = TB_FREQ / 200;
            uint64_t now = Timebase_Now();
            if (ch.lastSampleTb == 0 || now - ch.lastSampleTb > kPeriod * 16) ch.lastSampleTb = now - kPeriod;
            for (int n = 0; n < 16 && ch.lastSampleTb + kPeriod <= now; n++)
            {
                ch.lastSampleTb += kPeriod;
                Motion_Step(1.0f / 200);
                GuestCall(ctx, base, ch.samplingCb, chan);
            }
        }
    }
    PPC_ORIGINAL(KPADRead);
}
