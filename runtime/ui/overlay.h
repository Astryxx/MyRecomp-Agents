#pragma once
#include <d3d11.h>

struct SDL_Window;
union SDL_Event;

// In-game settings overlay (Dear ImGui), opened with F1 or both gamepad stick clicks.
// The game keeps running underneath; while the overlay is open the game sees no input.
void Overlay_Init(SDL_Window* window, ID3D11Device* device, ID3D11DeviceContext* ctx);
// Window thread: forwards input to the overlay (F1 / Esc toggle it). True if the event was
// consumed.
bool Overlay_HandleEvent(const SDL_Event& e);
// Render thread, once per presented frame, with the target (w x h) bound.
void Overlay_Render(float w, float h);
// Test aid: a BKR_UI_SHOT_OVERLAY / BKR_UI_SHOT_QUIT screenshot is due (the frame may be
// drawn off screen).
bool Overlay_ShotPending();
void Overlay_Toggle();
// The settings or the quit prompt is up (the game then sees no input).
bool Overlay_IsOpen();
// The Wii Remote's HOME button: the Wii HOME Menu is not reachable, so it asks "Quit the
// game?" instead (Y / N / Esc or the buttons). Scripted runs have no overlay and quit at once.
void Overlay_AskQuit();
// HOME while the quit prompt is up: keep playing. Returns false when the prompt is not up.
bool Overlay_KeepPlaying();
