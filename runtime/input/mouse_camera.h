#pragma once
// Turning the camera with the mouse: hold the "Turn camera" key or mouse button (default: the
// middle button) and move the mouse. The game's follow camera turns with the D-pad
// (rotate_camera); the mouse turns it directly instead (CameraRotateInput override), so a small
// movement turns it a little, without the D-pad's dead zone and without picking a gadget.
// While the key is held the Wii Remote pointer stays where it was. A click without moving still
// works as the other buttons bound to that key (by default Nunchuk C: centre the camera).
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
