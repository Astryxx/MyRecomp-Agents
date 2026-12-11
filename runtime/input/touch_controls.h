#pragma once
// On-screen touch controls for Android (touch_controls.cpp): a Nunchuk stick, the buttons of the
// Wii Remote and the Nunchuk, a D-pad, a Shake button and a gear button that opens the settings.
// A touch on a free part of the screen moves the pointer to that point. A short tap there also
// presses A, as a click does (F1 > Input > Touch controls). A touch that starts on a control does
// not move the pointer.
//
// The controls go into the same input as the keyboard and the gamepads (input.cpp), by Wii
// button: the gamepad bindings do not change them, and they are not a gamepad that competes with
// a real one. They hide while a gamepad is in use and come back at the next touch.
//
// Other platforms have no touch controls: there the functions do nothing.
#include "input.h"

union SDL_Event;
struct ImDrawList;

// Window thread, every event, before the overlay: true if the event was a finger that the
// controls used. Also notes whether SDL's mouse follows a finger (SDL makes mouse events from
// touches, which the settings overlay uses).
bool TouchControls_HandleEvent(const SDL_Event& e);
// Any thread: SDL's mouse state comes from a finger or a pen, not from a mouse. Then the mouse
// position and buttons are not mouse input for the game.
bool TouchControls_MouseIsTouch();

// Render thread: the controls are on the screen (on, not hidden by a gamepad, no overlay open).
bool TouchControls_Visible();
// Render thread, in the overlay's ImGui frame: draws the controls into dl for a w x h target.
// pxPerMm: pixels per millimetre of the screen. safe: the safe area in pixels (x0, y0, x1, y1).
void TouchControls_Draw(ImDrawList* dl, float w, float h, float pxPerMm, const float safe[4]);
// Render thread: the lower edge, in pixels, of the controls along the top of the screen. The
// overlay puts its hint and the frame-rate counter below it. 0 while the controls are hidden.
float TouchControls_TopReserve();

struct TouchInput
{
    PadState pad;    // buttons, the Nunchuk stick, and Shake (triggerR shakes the Wii Remote)
    bool pointer;    // a finger points: the pointer goes to (u, v)
    float u, v;      // fractions of the window, 0..1 (as SDL's finger positions)
};
// Input thread: the state of the controls. False while they are off or hidden.
bool TouchControls_Read(TouchInput& out);
// Input thread: a gamepad was used. The controls hide until the next touch.
void TouchControls_GamepadUsed();
