#pragma once
// Enters the name of the Sim with the PC keyboard. While the on-screen keyboard of Create-a-Sim is
// open (UIKeyboard.lua), typed characters go into the name field. Backspace deletes a character,
// Enter accepts and Esc cancels. The keys do not operate the buttons of the game during this time.
// The mouse and the controllers continue to work.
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
