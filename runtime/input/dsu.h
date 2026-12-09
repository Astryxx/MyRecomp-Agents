#pragma once
// DSU ("cemuhook") motion client, the protocol Dolphin's DSU Client reads: DS4Windows,
// BetterJoy (Joy-Cons, Switch Pro), SteamDeckGyroDSU, and phone apps serve controllers with
// gyro and accelerometer over UDP (default 127.0.0.1:26760). config.ini [DSU].
//
// What it gives the game: the controller's buttons and sticks (as a gamepad, through the
// [Gamepad] bindings), the gyro as the Wii Remote pointer (turn the controller to point), and
// the accelerometer as the Wii Remote's (real shakes and swings).
#include <cstdint>
#include <string>

struct DsuState
{
    uint32_t pad;          // SDL-style button bits (DsuButton), by position like a gamepad
    float lx, ly, rx, ry;  // sticks -1..1, up positive
    float l2, r2;          // analog triggers 0..1
    float accel[3];        // g, DSU axes (x right, y up, z towards the player)
    float gyro[3];         // deg/s: pitch, yaw, roll
    uint64_t motionUs;     // the server's motion timestamp
    bool touchClick;       // touchpad button (recentres the pointer)
};

enum DsuButton : uint32_t
{
    DSU_SOUTH = 1u << 0,   // Cross / B (Nintendo) -> "a"
    DSU_EAST = 1u << 1,    // Circle -> "b"
    DSU_WEST = 1u << 2,    // Square -> "x"
    DSU_NORTH = 1u << 3,   // Triangle -> "y"
    DSU_BACK = 1u << 4,    // Share
    DSU_GUIDE = 1u << 5,   // PS / Home
    DSU_START = 1u << 6,   // Options
    DSU_LSTICK = 1u << 7,
    DSU_RSTICK = 1u << 8,
    DSU_LSHOULDER = 1u << 9,
    DSU_RSHOULDER = 1u << 10,
    DSU_UP = 1u << 11,
    DSU_DOWN = 1u << 12,
    DSU_LEFT = 1u << 13,
    DSU_RIGHT = 1u << 14,
};

// Starts or stops the client thread to match g_config (call after settings change).
void Dsu_Apply();
// The latest state of the chosen slot, if a server sent one in the last half second.
bool Dsu_Read(DsuState& out);
// For the settings: a one-line description of the connection.
std::string Dsu_Status();
// Rotation (degrees) summed over every sample since the last call: yaw (+ = turned left) and
// pitch (+ = tilted up), with the gyro's resting noise removed. Samples arrive on the network
// thread, so turns made while the game is busy (loading) are not lost.
void Dsu_TakeRotation(float& yawDeg, float& pitchDeg);
// The SDL gamepad button name ("a", "dpup", ...) -> DsuButton bit, 0 if none.
uint32_t Dsu_ButtonFromName(const std::string& sdlName);
