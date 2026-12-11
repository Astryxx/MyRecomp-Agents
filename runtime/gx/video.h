#pragma once
#include <cstdint>
#include <d3d11.h>

struct VideoConfig
{
    int windowWidth = 1280;
    int windowHeight = 720;
    int internalScale = 0;     // 0 = Auto (follows the window); else the EFB resolution multiplier
    int msaa = 1;              // EFB samples per pixel (1 = off, 2, 4, 8)
    bool vsync = false;        // the game paces itself from VI interrupts
    bool widescreen = true;    // present 16:9
    bool fullscreen = false;
};

extern VideoConfig g_videoConfig;
extern ID3D11Device* g_device;
extern ID3D11DeviceContext* g_ctx;

bool Video_Init();
// Why Video_Init returned false. Device: D3D11CreateDevice or the swap chain failed (a GPU driver
// problem, Video_DeviceHelp). Window: SDL's video or the window failed. Shaders: the shaders of
// the present step did not compile.
enum class VideoInitError { None, Window, Device, Shaders };
VideoInitError Video_InitError();
// The message for the player when Video_InitError is Window or Shaders
const char* Video_InitErrorText();
// What to tell the player when no Direct3D 11 device can be created
const char* Video_DeviceHelp();
// Presents the given texture region (an XFB copy) to the window.
void Video_Present(ID3D11ShaderResourceView* srv, float u0, float v0, float u1, float v1);
bool Video_WindowClosed();
// Size in pixels of the game picture in the window (16:9 or 4:3 inside the client area, wider
// with ultrawide).
void Video_PictureSize(int& w, int& h);
// ... as it is drawn wide times wider than 16:9 (ultrawide; 0: as now)
void Video_PictureSizeAt(float wide, int& w, int& h);
// Width over height of the window's client area (any thread).
float Video_ClientAspect();
// Ultrawide: the renderer draws the picture this many times wider than 16:9 (render thread).
void Video_SetWide(float wide);
// Test aid (BKR_SHOT_WINDOW=1): script shots save the picture as shown in the window, at
// its full size, instead of the XFB copy. True when that mode is on.
bool Video_WindowShots();
void Video_SaveWindowShot(const char* path);
// The Screenshot key: saves the next presented game picture as a PNG in "screenshots" next
// to the exe (any thread).
void Video_RequestScreenshot();
// Applied on the window thread (settings changed while the game runs)
void Video_SetFullscreen(bool on);
void Video_SetWindowSize(int width, int height);
// The game window has the keyboard focus (input is only read then).
bool Video_HasFocus();
// The SDL_Window of the game.
void* Video_Window();
// The graphics card the game draws with (bug reports, error messages).
const char* Video_AdapterName();
// How long the last Present() blocked, in ms (the driver waits when the GPU is behind).
double Video_LastPresentBlockMs();
// Called on the render thread right before each Present() (the renderer's GPU frame timer).
void Video_SetBeforePresent(void (*fn)());
