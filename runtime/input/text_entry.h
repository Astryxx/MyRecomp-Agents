#pragma once
// Typing the Sim's name with the PC keyboard. While the game's on-screen keyboard
// (UIKeyboard.lua, Create-a-Sim) is open, typed characters go into its name field, Backspace
// deletes, Enter accepts like its check mark and Esc cancels like its X. The keyboard's keys
// press no game buttons meanwhile; the mouse and controllers work as before.
#include <SDL3/SDL.h>
#include <cstdint>

struct PPCContext;

// window thread: every event (true = used), then once after each batch of events. active =
// the window has the focus and the settings overlay is closed.
bool TextEntry_HandleEvent(const SDL_Event& e);
void TextEntry_WindowTick(SDL_Window* win, bool active);
// any thread: the keyboard screen is open and takes typing
bool TextEntry_Active();
// game thread, once per frame outside any Lua call (kernel/debug_lua.cpp's
// PackageLoadManager_Update override)
void TextEntry_GameTick(PPCContext& ctx, uint8_t* base);
