#pragma once
// Mouse camera: hold the "Turn camera" key (default: the middle mouse button) and move the mouse.
// The follow camera of the game turns with the D-pad (rotate_camera). The CameraRotateInput
// override turns it directly with the mouse, so there is no dead zone, and the D-pad does not
// select a gadget. The pointer does not move while the key is held. A click without a movement
// operates the other functions of the key (default: Nunchuk C, center the camera).
#include <SDL3/SDL.h>
#include <vector>

// input thread: the keys bound to "Turn camera" (SDL scancodes or kMouseCode + button)
void MouseCamera_SetKeys(const std::vector<int>& keys);
// window thread: every event, then once after each batch of events. active = the window has
// the focus and the settings overlay is closed.
void MouseCamera_HandleEvent(const SDL_Event& e);
void MouseCamera_WindowTick(SDL_Window* win, bool active);
// input thread
bool MouseCamera_Dragging();                // a turn key is held: the pointer stays still
int MouseCamera_TakeClick();                // a turn key released without moving the mouse, or 0
