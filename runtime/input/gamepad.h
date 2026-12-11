#pragma once
// Gamepads of all brands through SDL3. config.ini [Gamepad] binds the buttons by position (the
// defaults are in input/bindings.cpp). Back + Start is also HOME. The left stick is the Nunchuk
// stick, and the right stick moves the pointer. LT shakes the Nunchuk and RT shakes the Wii Remote
// (motion.cpp). A click of the two sticks opens the settings. The last gamepad that the player
// used is the active gamepad.
#include "input.h"

union SDL_Event;

// Window thread, once SDL's gamepad subsystem is up; connected pads arrive as events.
void Gamepad_Init();
// Window thread: gamepad hotplug events.
void Gamepad_HandleEvent(const SDL_Event& e);
// Reads the active gamepad (false if none, or the game window is not in front).
bool Gamepad_Read(PadState& out);
void Gamepad_Rumble(bool on);
// The bindings changed (config.ini [Gamepad]); applied on the next read.
void Gamepad_ReloadBindings();
