#pragma once
// Real Wii Remotes (RVL-CNT-01 and RVL-CNT-01-TR), paired with Windows over Bluetooth or
// connected through a Mayflash DolphinBar in its Wii Remote mode (mode 4). Talks the remote's
// own HID protocol, as Dolphin's real Wii Remote support does: buttons, the accelerometer, the
// IR camera (the pointer, from the real sensor bar), the Nunchuk, rumble and the player LED.
// The first remote that answers drives the game's Wii Remote on channel 0; the PC's other
// controls keep working alongside it. config.ini [WiiRemote].
#include <cstdint>
#include <string>

struct RealRemoteState
{
    uint16_t buttons;        // WPAD button bits of the remote (left 0x0001 ... home 0x8000), plus
                             // the Nunchuk's Z 0x2000 and C 0x4000
    float acc[3];            // g, the remote's axes as WPAD reports them (level, buttons up: z = +1)
    struct Dot { uint16_t x, y; bool seen; } dots[4];   // IR camera, 1024 x 768
    bool nunchuk;
    float stick[2];          // Nunchuk stick, -1..1 from its calibrated centre (up positive)
    float nunAcc[3];         // g
    uint8_t battery;         // 0..255 from the status report
};

// Starts or stops the driver thread to match g_config (call after settings change).
void RealRemote_Apply();
// The connected remote's latest input, false when none is connected and in use.
bool RealRemote_Get(RealRemoteState& out);
void RealRemote_SetRumble(bool on);
// For the settings: a one-line description ("Connected: Wii Remote with Nunchuk, battery 80%").
std::string RealRemote_Status();
