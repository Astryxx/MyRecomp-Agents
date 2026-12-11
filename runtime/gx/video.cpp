// Window (SDL3), D3D11 device and presentation. The window has its own thread, which also runs the
// event loop of SDL. The render thread presents the swap chain into the window.
#include "../kernel/paths.h"
#include "video.h"
#include "../input/mouse_camera.h"
#include "../input/text_entry.h"
#include "postfx.h"
#include "../config.h"
#include "../log.h"
#include "../input/gamepad.h"
#include "../ui/overlay.h"
#include "../ui/notice.h"
#include "../kernel/host.h"
#include "../audio/audio_out.h"
#include "../input/input.h"
#include <algorithm>
#include <map>
#include <mutex>
#include <vector>

#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include "../android/gpu_driver.h"
#include "../ui/i18n.h"
#include <vulkan/vulkan.h>
#include <chrono>
#endif

#include <atomic>
#include <d3dcompiler.h>
#include <dxgi1_2.h>
#ifdef _WIN32
#include <dxgi1_6.h>   // IDXGIFactory6::EnumAdapterByGpuPreference
#endif
#include <ctime>
#include <filesystem>
#include <format>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#include <string>
#else
// winerror.h values that DXVK-native's headers can lack
#ifndef DXGI_ERROR_DEVICE_HUNG
#define DXGI_ERROR_DEVICE_HUNG ((HRESULT)0x887A0006)
#endif
#ifndef DXGI_ERROR_DRIVER_INTERNAL_ERROR
#define DXGI_ERROR_DRIVER_INTERNAL_ERROR ((HRESULT)0x887A0020)
#endif
#endif

VideoConfig g_videoConfig;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;

static SDL_Window* s_window = nullptr;
static void* s_nativeWindow = nullptr;   // what the swap chain presents to (HWND on Windows)
static IDXGISwapChain1* s_swapchain = nullptr;
#ifdef _WIN32
static ID3D11InfoQueue* s_infoQueue = nullptr;   // BKR_D3D_DEBUG
#endif
static ID3D11RenderTargetView* s_backbufferRTV = nullptr;
static std::atomic<bool> s_closed{ false };
static std::atomic<bool> s_resized{ false };
static std::atomic<bool> s_focused{ false };
static std::atomic<bool> s_minimized{ false };
static std::atomic<int> s_clientW{ 1 }, s_clientH{ 1 };
static ID3D11VertexShader* s_blitVS = nullptr;
static ID3D11PixelShader* s_blitPS = nullptr;
static ID3D11SamplerState* s_linearSampler = nullptr;
static ID3D11Buffer* s_blitCB = nullptr;
static ID3D11RasterizerState* s_blitRS = nullptr;
static ID3D11BlendState* s_blitBS = nullptr;
static ID3D11DepthStencilState* s_blitDS = nullptr;
// UI screenshots of a minimized test window (BKR_UI_SHOT_OVERLAY): drawn off screen
static ID3D11Texture2D* s_shotTex = nullptr;
static ID3D11RenderTargetView* s_shotRTV = nullptr;
// BKR_SHOT_WINDOW: the presented picture (before the overlay), kept for the script's next shot
static ID3D11Texture2D* s_winShot = nullptr;

#ifdef __ANDROID__
// ---- Android: the app in the background ----
// In the background Android destroys the surface of the window, and presenting to it fails. SDL
// reports the change with app events. An event watch (AppEventWatch) gets them at once, on the
// window thread. The normal event loop gets them only after the app comes back, because SDL
// blocks the thread that pumps the events while the app is paused. While the app is in the
// background:
// - the game pauses (g_pauseRequested, the same as "Pause when the window is in the background"),
// - Video_Present draws nothing and does not touch the swap chain.
// Video_Present holds s_presentMutex while it presents a frame. Thus the watch can wait until the
// render thread is out of the swap chain. When the app comes back, SDL has a new surface (a new
// ANativeWindow), and Video_Present makes a new swap chain for it.
static std::atomic<bool> s_background{ false };
static bool s_pausedBeforeBackground = false;   // window thread
static std::timed_mutex s_presentMutex;
static void* s_swapchainSurface = nullptr;      // the ANativeWindow of the swap chain (render thread)
static int s_presentsNotShown = 0;              // presents in a row that showed nothing (render thread)
static uint64_t s_lastSwapchainTry = 0;         // Host_Counter() of the last try (render thread)
#endif

static float PictureAspect();

static VideoInitError s_initError = VideoInitError::None;
static std::string s_initErrorText;   // Window: set by the window thread before it reports the failure
VideoInitError Video_InitError() { return s_initError; }
const char* Video_InitErrorText() { return s_initErrorText.c_str(); }

void Video_PictureSize(int& w, int& h) { Video_PictureSizeAt(0.0f, w, h); }

void Video_PictureSizeAt(float wide, int& w, int& h)
{
    float cw = (float)s_clientW, ch = (float)s_clientH;
    float aspect = wide > 0.0f && g_videoConfig.widescreen ? 16.0f / 9.0f * wide : PictureAspect();
    float dw = cw, dh = ch;
    if (cw / ch > aspect) dw = ch * aspect;
    else dh = cw / aspect;
    w = std::max(1, (int)(dw + 0.5f));
    h = std::max(1, (int)(dh + 0.5f));
}

bool Video_WindowShots()
{
    static const bool on = getenv("BKR_SHOT_WINDOW") != nullptr;
    return on;
}

void Video_SaveWindowShot(const char* path)
{
    if (!s_winShot) return;
    D3D11_TEXTURE2D_DESC d;
    s_winShot->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* st = nullptr;
    if (FAILED(g_device->CreateTexture2D(&d, nullptr, &st))) return;
    g_ctx->CopyResource(st, s_winShot);
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(g_ctx->Map(st, 0, D3D11_MAP_READ, 0, &m)))
    {
        FILE* f = nullptr;
        if (!fopen_s(&f, path, "wb") && f)
        {
            uint32_t w = d.Width, h = d.Height, rowBytes = w * 3, pad = (4 - rowBytes % 4) % 4, img = (rowBytes + pad) * h;
            uint8_t hdr[54] = { 'B', 'M' };
            auto put32 = [&](int o, uint32_t v) { memcpy(hdr + o, &v, 4); };
            put32(2, 54 + img); put32(10, 54); put32(14, 40); put32(18, w); put32(22, h);
            hdr[26] = 1; hdr[28] = 24; put32(34, img);
            fwrite(hdr, 1, 54, f);
            std::vector<uint8_t> row(rowBytes + pad);
            for (int y = (int)h - 1; y >= 0; y--)
            {
                const uint8_t* src = (const uint8_t*)m.pData + (size_t)y * m.RowPitch;
                for (uint32_t x = 0; x < w; x++)
                {
                    row[x * 3 + 0] = src[x * 4 + 2];
                    row[x * 3 + 1] = src[x * 4 + 1];
                    row[x * 3 + 2] = src[x * 4 + 0];
                }
                fwrite(row.data(), 1, row.size(), f);
            }
            fclose(f);
        }
        g_ctx->Unmap(st, 0);
    }
    st->Release();
}
// requests from other threads, handled on the window thread
static Uint32 s_evtFullscreen = 0, s_evtWindowSize = 0;

// Ultrawide (kernel/ultrawide.cpp): how many times wider than 16:9 the renderer draws the picture
static std::atomic<float> s_wide{ 1.0f };
void Video_SetWide(float wide) { s_wide = wide; }

float Video_ClientAspect()
{
    const int w = s_clientW, h = s_clientH;
    return w > 0 && h > 0 ? (float)w / (float)h : 16.0f / 9.0f;
}

static float PictureAspect() { return g_videoConfig.widescreen ? 16.0f / 9.0f * s_wide.load() : 4.0f / 3.0f; }

// Draws the texture region (u0, v0)-(u1, v1) into the rectangle (x0, y0, dw, dh) of the bound
// w x h render target (viewport already set).
static void DrawPicture(ID3D11ShaderResourceView* srv, float u0, float v0, float u1, float v1,
                        float w, float h, float x0, float y0, float dw, float dh)
{
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    D3D11_TEXTURE2D_DESC sd{};
    ((ID3D11Texture2D*)res)->GetDesc(&sd);
    res->Release();
    float cb[12] = { u0, v0, u1, v1,
                     x0 / w * 2 - 1, 1 - y0 / h * 2, (x0 + dw) / w * 2 - 1, 1 - (y0 + dh) / h * 2,
                     (u1 - u0) * sd.Width / dw, (v1 - v0) * sd.Height / dh, 0, 0 };
    D3D11_MAPPED_SUBRESOURCE m;
    g_ctx->Map(s_blitCB, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    memcpy(m.pData, cb, sizeof(cb));
    g_ctx->Unmap(s_blitCB, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_ctx->VSSetShader(s_blitVS, nullptr, 0);
    g_ctx->VSSetConstantBuffers(0, 1, &s_blitCB);
    g_ctx->PSSetShader(s_blitPS, nullptr, 0);
    g_ctx->PSSetShaderResources(0, 1, &srv);
    g_ctx->PSSetSamplers(0, 1, &s_linearSampler);
    g_ctx->RSSetState(s_blitRS);
    g_ctx->OMSetBlendState(s_blitBS, nullptr, 0xFFFFFFFF);
    g_ctx->OMSetDepthStencilState(s_blitDS, 0);
    g_ctx->GSSetShader(nullptr, nullptr, 0);
    g_ctx->Draw(4, 0);
    ID3D11ShaderResourceView* nullSrv = nullptr;
    g_ctx->PSSetShaderResources(0, 1, &nullSrv);
}

// ---- Screenshot key (BTN_SCREENSHOT) ----
// Saves the game picture without the overlay as a PNG file in screenshots/ in the data folder.
// The picture has the internal resolution and the aspect on the screen. The program reads the
// GPU copy one or more frames later, and a separate thread writes the file. Thus a screenshot
// does not stop the game.
static std::atomic<bool> s_shotRequested{ false };
static ID3D11Texture2D* s_shotPicTex = nullptr;      // render target, kept while the size stays
static ID3D11RenderTargetView* s_shotPicRTV = nullptr;
static ID3D11Texture2D* s_shotStaging = nullptr;     // the copy waiting for the GPU
static std::mutex s_shotSaveMutex;                   // one PNG written at a time (file names)

void Video_RequestScreenshot() { s_shotRequested = true; }

// Worker thread: writes the PNG (to a temporary name first, so a half-written file never has
// the real name) and tells the player where it went.
static void SaveScreenshot(int w, int h, std::vector<uint8_t> rgba)
{
    std::lock_guard lk(s_shotSaveMutex);
    namespace fs = std::filesystem;
    std::error_code ec;
#ifdef __ANDROID__
    // Android: the drop folder, because USB and "adb pull" reach it and not the data folder
    const fs::path dir = (Host_DropFolder().empty() ? Paths_Data() : Host_DropFolder()) / "screenshots";
#else
    const fs::path dir = Paths_Data() / "screenshots";
#endif
    fs::create_directories(dir, ec);
    time_t t = time(nullptr);
    tm lt{};
#ifdef _WIN32
    localtime_s(&lt, &t);
#else
    localtime_r(&t, &lt);
#endif
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H-%M-%S", &lt);
    fs::path path = dir / (std::string("MyRecompAgents ") + stamp + ".png");
    for (int n = 2; fs::exists(path, ec); n++)
        path = dir / std::format("MyRecompAgents {} ({}).png", stamp, n);
    fs::path tmp = path;
    tmp += ".tmp";
    bool ok = false;
    if (SDL_Surface* s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, rgba.data(), w * 4))
    {
        ok = SDL_SavePNG(s, (const char*)tmp.u8string().c_str());
        SDL_DestroySurface(s);
    }
    if (ok)
    {
        fs::rename(tmp, path, ec);
        ok = !ec;
    }
    if (ok)
    {
        LOG_INFO("screenshot saved: {} ({}x{})", (const char*)path.u8string().c_str(), w, h);
        Overlay_Notice("Screenshot saved", (const char*)(fs::path("screenshots") / path.filename()).u8string().c_str());
    }
    else
    {
        LOG_WARN("screenshot not saved to {}: {}", (const char*)dir.u8string().c_str(), ec ? ec.message() : SDL_GetError());
        fs::remove(tmp, ec);
        Overlay_Notice("Screenshot not saved", "The game folder could not be written to. Details are in MyRecompAgents.log.");
    }
}

// Render thread, from Video_Present: start a requested shot, or finish one the GPU is done with.
static void ScreenshotFrame(ID3D11ShaderResourceView* srv, float u0, float v0, float u1, float v1)
{
    if (s_shotStaging)
    {
        D3D11_MAPPED_SUBRESOURCE m{};
        const HRESULT hr = g_ctx->Map(s_shotStaging, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
            return;   // next frame
        D3D11_TEXTURE2D_DESC d;
        s_shotStaging->GetDesc(&d);
        if (SUCCEEDED(hr) && m.pData)
        {
            std::vector<uint8_t> rgba((size_t)d.Width * d.Height * 4);
            for (uint32_t y = 0; y < d.Height; y++)
                memcpy(&rgba[(size_t)y * d.Width * 4], (const uint8_t*)m.pData + (size_t)y * m.RowPitch, (size_t)d.Width * 4);
            for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;   // the XFB's alpha is not a picture
            g_ctx->Unmap(s_shotStaging, 0);
            std::thread(SaveScreenshot, (int)d.Width, (int)d.Height, std::move(rgba)).detach();
        }
        else
            LOG_WARN("screenshot: reading the picture failed ({:08x})", (uint32_t)hr);
        s_shotStaging->Release();
        s_shotStaging = nullptr;
    }
    if (!srv || !s_shotRequested.exchange(false))
        return;
    ID3D11Resource* res = nullptr;
    srv->GetResource(&res);
    D3D11_TEXTURE2D_DESC sd{};
    ((ID3D11Texture2D*)res)->GetDesc(&sd);
    res->Release();
    const int h = std::clamp((int)((v1 - v0) * sd.Height + 0.5f), 1, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
    const int w = std::clamp((int)(h * PictureAspect() + 0.5f), 1, D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
    D3D11_TEXTURE2D_DESC td{};
    if (s_shotPicTex) s_shotPicTex->GetDesc(&td);
    if (!s_shotPicTex || td.Width != (UINT)w || td.Height != (UINT)h)
    {
        if (s_shotPicRTV) s_shotPicRTV->Release();
        if (s_shotPicTex) s_shotPicTex->Release();
        s_shotPicRTV = nullptr;
        s_shotPicTex = nullptr;
        td = {};
        td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(g_device->CreateTexture2D(&td, nullptr, &s_shotPicTex)) ||
            FAILED(g_device->CreateRenderTargetView(s_shotPicTex, nullptr, &s_shotPicRTV)))
        {
            LOG_WARN("screenshot: no {}x{} render target", w, h);
            if (s_shotPicTex) s_shotPicTex->Release();
            s_shotPicTex = nullptr;
            return;
        }
    }
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(g_device->CreateTexture2D(&td, nullptr, &s_shotStaging)))
    {
        LOG_WARN("screenshot: no {}x{} staging texture", w, h);
        s_shotStaging = nullptr;
        return;
    }
    D3D11_VIEWPORT vp{ 0, 0, (float)w, (float)h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    g_ctx->OMSetRenderTargets(1, &s_shotPicRTV, nullptr);
    DrawPicture(srv, u0, v0, u1, v1, (float)w, (float)h, 0, 0, (float)w, (float)h);
    g_ctx->CopyResource(s_shotStaging, s_shotPicTex);
}

static void Quit()
{
    // A closed window ends the program. The runtime writes saves to the host NAND immediately, so
    // no data is lost. The program exits directly, because the guest, GX and audio threads can be
    // active.
    s_closed = true;
    LOG_INFO("window closed, exiting");
    Input_StopRumble();
    fflush(nullptr);
    _Exit(0);
}

// false while minimized (no client area): the swap chain keeps its size then
static bool UpdateClientSize()
{
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(s_window, &w, &h);
    s_minimized = (SDL_GetWindowFlags(s_window) & SDL_WINDOW_MINIMIZED) || w <= 0 || h <= 0;
    if (s_minimized) return false;
    s_clientW = w;
    s_clientH = h;
    return true;
}

static void HandleEvent(const SDL_Event& e)
{
    if (Overlay_HandleEvent(e)) return;   // the settings overlay has the input
    if (TextEntry_HandleEvent(e)) return;   // typing into the game's keyboard
    Gamepad_HandleEvent(e);
    MouseCamera_HandleEvent(e);
    switch (e.type)
    {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        Quit();
        break;
    case SDL_EVENT_AUDIO_DEVICE_ADDED:
    case SDL_EVENT_AUDIO_DEVICE_REMOVED:
        if (!e.adevice.recording) AudioOut_DevicesChanged();
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_MINIMIZED:
    case SDL_EVENT_WINDOW_RESTORED:
        if (UpdateClientSize()) s_resized = true;
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        s_focused = e.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
        if (!s_focused) Input_StopRumble();
        // never in scripted test runs: a paused game stops their clock (fields) and they
        // would wait forever while the PC is used for something else
        if (g_config.pauseOnFocusLoss && !Input_ScriptActive())
        {
            extern std::atomic<bool> g_pauseRequested;
            g_pauseRequested = !s_focused;
        }
        break;
    case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) break;
        if (e.key.scancode == SDL_SCANCODE_F11 || (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT)))
        {
#ifndef __ANDROID__   // Android: the window always fills the screen
            bool on = !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(s_window, on);
            g_config.fullscreen = on;
#endif
        }
        else if (e.key.scancode == SDL_SCANCODE_F1)
            Overlay_Toggle();
        else if (e.key.scancode == SDL_SCANCODE_A && (e.key.mod & SDL_KMOD_CTRL) && (e.key.mod & SDL_KMOD_SHIFT))
            AudioOut_RequestCapture();   // F1 > Audio > Report a sound problem
        break;
    default:
#ifndef __ANDROID__   // Android: the window always fills the screen
        if (e.type == s_evtFullscreen) SDL_SetWindowFullscreen(s_window, e.user.code != 0);
        else if (e.type == s_evtWindowSize && !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN))
            SDL_SetWindowSize(s_window, e.user.code >> 16, e.user.code & 0xFFFF);
#endif
        break;
    }
}

#ifdef __ANDROID__
// SDL calls this when it adds an event to the queue, on the thread that adds it. The Android app
// events come from the window thread while it pumps the events, before SDL blocks it for the
// pause.
static bool SDLCALL AppEventWatch(void*, SDL_Event* e)
{
    extern std::atomic<bool> g_pauseRequested;
    switch (e->type)
    {
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        if (s_background.exchange(true)) break;
        s_pausedBeforeBackground = g_pauseRequested.exchange(true);
        LOG_INFO("app: in the background; the game pauses and no frames are presented");
        {
            // After the lock, the render thread does not touch the swap chain until the app comes
            // back. The time limit prevents a deadlock if the render thread is stuck in Present.
            std::unique_lock lk(s_presentMutex, std::defer_lock);
            if (!lk.try_lock_for(std::chrono::milliseconds(500)))
                LOG_WARN("app: the render thread did not finish its frame in 500 ms");
        }
        break;
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        if (!s_background.exchange(false)) break;
        g_pauseRequested = s_pausedBeforeBackground;
        LOG_INFO("app: in the foreground again; the game continues");
        break;
    case SDL_EVENT_LOW_MEMORY:
        LOG_WARN("app: Android reports low memory");
        break;
    case SDL_EVENT_TERMINATING:
        LOG_INFO("app: Android ends the app");
        fflush(nullptr);
        break;
    default:
        break;
    }
    return true;
}
#endif

static void WindowThread(std::atomic<int>* ready)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // focus is checked by the input code
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_WII, "0");   // wiimote_real.cpp controls Wii Remotes, not the gamepad code of SDL
#ifdef __ANDROID__
    // SDL sets the orientation of the activity again when it makes the window. Without this hint
    // it can allow portrait. Landscape only, as in the manifest and the launcher. A hint of default
    // priority does not replace a value set before.
    SDL_SetHintWithPriority(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight", SDL_HINT_DEFAULT);
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
    {
        LOG_ERROR("SDL video init failed: {}", SDL_GetError());
        s_initErrorText = SDL_GetError();
        *ready = -1;
        return;
    }
    s_evtFullscreen = SDL_RegisterEvents(2);
    s_evtWindowSize = s_evtFullscreen + 1;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (g_videoConfig.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    int width = g_videoConfig.windowWidth, height = g_videoConfig.windowHeight;
#ifdef __ANDROID__
    // The whole screen, landscape. Not resizable: SDL then allows all orientations. A Vulkan
    // window: SDL makes no EGL surface, which would block the Vulkan surface of DXVK.
    flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_VULKAN;
    if (const SDL_DisplayMode* mode = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay()))
    {
        width = std::max(mode->w, mode->h);
        height = std::min(mode->w, mode->h);
    }
    SDL_AddEventWatch(AppEventWatch, nullptr);
#endif
    s_window = SDL_CreateWindow("MyRecomp - Agents", width, height, flags);
    if (!s_window)
    {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        s_initErrorText = SDL_GetError();
        *ready = -1;
        return;
    }
#ifdef __ANDROID__
    {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(s_window, &pw, &ph);
        LOG_INFO("window: {} x {} pixels, full screen", pw, ph);
    }
#endif
#ifdef _WIN32
    s_nativeWindow = SDL_GetPointerProperty(SDL_GetWindowProperties(s_window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
#else
    s_nativeWindow = s_window;   // DXVK's native build presents to SDL windows
#endif
    UpdateClientSize();
    Gamepad_Init();
    *ready = 1;
    for (;;)
    {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100))
            do
            {
                HandleEvent(e);
            } while (SDL_PollEvent(&e));
        // also without events: the game's keyboard screen opens on the game thread, and text
        // input must be on before the first key
        MouseCamera_WindowTick(s_window, s_focused && !Overlay_IsOpen());
        TextEntry_WindowTick(s_window, s_focused && !Overlay_IsOpen());
        // the game draws its own Wii Remote pointer; the overlay needs the mouse cursor
        bool showCursor = Overlay_IsOpen();
        if (showCursor != SDL_CursorVisible()) showCursor ? SDL_ShowCursor() : SDL_HideCursor();
    }
}

static ID3DBlob* Compile(const char* src, const char* entry, const char* target)
{
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(src, strlen(src), nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &err);
    if (FAILED(hr))
    {
        LOG_ERROR("shader compile failed: {}", err ? (const char*)err->GetBufferPointer() : "?");
        if (err) err->Release();
        return nullptr;
    }
    if (err) err->Release();
    return blob;
}

static const char* kBlitHLSL = R"(
cbuffer C : register(b0) { float4 uvRect; float4 dstRect; float4 footprint; };
Texture2D tex : register(t0);
SamplerState samp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V vs(uint id : SV_VertexID) {
    V o;
    float2 t = float2((id << 1) & 2, id & 2) * 0.5;   // 0..1 quad corners (triangle strip of 4)
    t = float2(id & 1, id >> 1);
    o.pos = float4(lerp(dstRect.x, dstRect.z, t.x), lerp(dstRect.y, dstRect.w, t.y), 0, 1);
    o.uv = lerp(uvRect.xy, uvRect.zw, t);
    return o;
}
// footprint.xy: source texels per window pixel. Enlarging (both <= 1): bilinear. Shrinking
// (the internal resolution is above the window's): area sampling, each window pixel averages
// the source texels it covers, weighted by overlap. A single bilinear tap would skip texels
// and make edges jagged and shimmer.
float4 ps(V i) : SV_Target
{
    float2 fp = footprint.xy;
    if (fp.x <= 1.0 && fp.y <= 1.0) return float4(tex.Sample(samp, i.uv).rgb, 1.0);
    uint tw, th;
    tex.GetDimensions(tw, th);
    fp = max(fp, 1.0);
    float2 c = i.uv * float2(tw, th);
    float2 lo = c - fp * 0.5, hi = c + fp * 0.5;
    int2 a = max(int2(floor(lo)), 0), b = min(int2(ceil(hi)) - 1, int2(tw, th) - 1);
    float3 sum = 0;
    float wsum = 0;
    [loop] for (int y = a.y; y <= b.y; y++)
    {
        float wy = min(hi.y, y + 1.0) - max(lo.y, (float)y);
        [loop] for (int x = a.x; x <= b.x; x++)
        {
            float w = (min(hi.x, x + 1.0) - max(lo.x, (float)x)) * wy;
            sum += tex.Load(int3(x, y, 0)).rgb * w;
            wsum += w;
        }
    }
    return float4(sum / max(wsum, 1e-6), 1.0);
}
)";

static void CreateBackbufferRTV()
{
    ID3D11Texture2D* bb = nullptr;
    s_swapchain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    g_device->CreateRenderTargetView(bb, nullptr, &s_backbufferRTV);
    bb->Release();
}

// What a bug report needs to tell graphics problems apart: Wine/Proton (its D3D11 is DXVK
// or wined3d, its HLSL compiler vkd3d-shader) and which d3dcompiler DLL is loaded.
static void LogPlatform()
{
#ifdef _WIN32
    using WineVersionFn = const char*(__cdecl*)();
    if (auto wineVersion = (WineVersionFn)(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version"))
        LOG_INFO("running under Wine {}", wineVersion());
    if (HMODULE dc = GetModuleHandleW(L"d3dcompiler_47.dll"))
    {
        wchar_t path[MAX_PATH];
        char utf8[MAX_PATH * 3];
        GetModuleFileNameW(dc, path, MAX_PATH);
        WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), nullptr, nullptr);
        LOG_INFO("HLSL compiler: {}", utf8);
    }
#endif
}

const char* Video_DeviceHelp()
{
#ifdef _WIN32
    return "Could not start Direct3D 11. Check that your graphics driver is installed and up to date.";
#elif defined(__ANDROID__)
    // The GPU driver in use (android/gpu_driver.cpp) and why it can fail. Every caller stops the
    // program right after this (FATAL), and the player cannot reach the settings, so the next start
    // tries another driver setting (GpuDriver_SwitchForNextStart). Built once, at the first call.
    // Fatal (log.cpp) adds the offer to save a bug report.
    static std::string s_help;
    if (!s_help.empty()) return s_help.c_str();
    const GpuDriverInfo& gpu = GpuDriver_Info();
    std::string driver = gpu.name.empty() ? std::string("?") : gpu.name, details;
    for (const std::string* part : { &gpu.device, &gpu.version })
        if (!part->empty()) details += (details.empty() ? "" : ", ") + *part;
    if (!details.empty()) driver += " (" + details + ")";
    s_help = std::string(TR("Could not start Direct3D 11 on Vulkan (DXVK).")) + "\n\n" + TRF("GPU driver: {0}", { driver });
    if (!gpu.problem.empty()) s_help += "\n" + gpu.problem;
    const std::string next = GpuDriver_SwitchForNextStart();
    if (!next.empty()) s_help += "\n\n" + TRF("The next start uses {0}. Open the app again to try it.", { next });
    else s_help += "\n\n" + std::string(TR("There is no other GPU driver setting to try."));
    return s_help.c_str();
#else
    return "Could not start Direct3D 11 on Vulkan (DXVK). Check that a Vulkan driver for your GPU is "
           "installed (vulkaninfo lists it), e.g. mesa-vulkan-drivers or the NVIDIA driver.";
#endif
}

static std::string s_adapterName = "unknown";   // for the lost-device message and bug reports
const char* Video_AdapterName() { return s_adapterName.c_str(); }
static double s_presentBlockMs = 0;   // render thread
double Video_LastPresentBlockMs() { return s_presentBlockMs; }
static void (*s_beforePresent)() = nullptr;
void Video_SetBeforePresent(void (*fn)()) { s_beforePresent = fn; }

#ifdef __ANDROID__
// DXVK's interface for Vulkan interop (src/dxgi/dxgi_interfaces.h in DXVK's source). Its
// installed headers do not have it.
MIDL_INTERFACE("3a6d8f2c-b0e8-4ab4-b4dc-4fd24891bfa5")
IDXGIVkInteropAdapter : public IUnknown
{
    virtual void STDMETHODCALLTYPE GetVulkanHandles(VkInstance* pInstance, VkPhysicalDevice* pPhysDev) = 0;
};
__CRT_UUID_DECL(IDXGIVkInteropAdapter, 0x3a6d8f2c, 0xb0e8, 0x4ab4, 0xb4, 0xdc, 0x4f, 0xd2, 0x48, 0x91, 0xbf, 0xa5);

// Bug reports from phones need the GPU, the Vulkan version and the driver build. DXGI does not
// tell them, so the program asks Vulkan through DXVK.
static void LogVulkanDriver(IDXGIAdapter* adapter)
{
    IDXGIVkInteropAdapter* interop = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIVkInteropAdapter), (void**)&interop)) && interop)
    {
        interop->GetVulkanHandles(&instance, &gpu);
        interop->Release();
    }
    // the driver that DXVK uses: SDL's loader is the phone's own driver, and its functions do not
    // work on an instance of Turnip
    PFN_vkGetInstanceProcAddr getProc = GpuDriver_GetInstanceProcAddr();
    auto getProps = getProc && instance ? (PFN_vkGetPhysicalDeviceProperties2)getProc(instance, "vkGetPhysicalDeviceProperties2") : nullptr;
    if (!getProps || !gpu)
    {
        LOG_INFO("Vulkan driver: unknown (DXVK did not give its Vulkan handles)");
        return;
    }
    VkPhysicalDeviceDriverProperties driver{};
    driver.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
    VkPhysicalDeviceProperties2 props{};
    props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    props.pNext = &driver;
    getProps(gpu, &props);
    const VkPhysicalDeviceProperties& p = props.properties;
    LOG_INFO("Vulkan: {} (vendor {:04x}, device {:08x}), Vulkan {}.{}.{}", (const char*)p.deviceName, p.vendorID, p.deviceID,
             VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
    LOG_INFO("Vulkan driver: {}; {} (driver version {:08x}, conformance {}.{}.{}.{})", (const char*)driver.driverName,
             (const char*)driver.driverInfo, p.driverVersion, driver.conformanceVersion.major, driver.conformanceVersion.minor,
             driver.conformanceVersion.subminor, driver.conformanceVersion.patch);
}

// Render thread, s_presentMutex held. Makes a new swap chain for the window's surface. The old
// swap chain goes first: DXVK frees its Vulkan swap chain and surface when the last reference
// goes. The new swap chain gets a Vulkan surface from SDL's current ANativeWindow.
static bool AndroidNewSwapChain(void* surface)
{
    s_resized = false;   // the new swap chain gets the current size of the window
    g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (s_backbufferRTV) s_backbufferRTV->Release();
    s_backbufferRTV = nullptr;
    if (s_swapchain) s_swapchain->Release();
    s_swapchain = nullptr;
    IDXGIDevice* dxgiDev = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory2* factory = nullptr;
    HRESULT hr = g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev);
    if (SUCCEEDED(hr)) hr = dxgiDev->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
    if (SUCCEEDED(hr))
    {
        DXGI_SWAP_CHAIN_DESC1 sd{};   // as in Video_Init
        sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = 2;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        hr = factory->CreateSwapChainForHwnd(g_device, (HWND)s_nativeWindow, &sd, nullptr, nullptr, &s_swapchain);
    }
    if (factory) factory->Release();
    if (adapter) adapter->Release();
    if (dxgiDev) dxgiDev->Release();
    if (FAILED(hr) || !s_swapchain)
    {
        static int s_logs = 0;
        if (++s_logs <= 10) LOG_WARN("video: no new swap chain for the window yet ({:08x})", (uint32_t)hr);
        s_swapchain = nullptr;
        return false;
    }
    CreateBackbufferRTV();
    s_swapchainSurface = surface;
    s_presentsNotShown = 0;
    s_lastSwapchainTry = 0;
    LOG_INFO("video: new swap chain for the window's surface");
    return true;
}

// Render thread, s_presentMutex held: true when a frame can be presented now. Makes a new swap
// chain when SDL has a new surface (after the background) or when presenting kept failing.
static bool AndroidReadyToPresent()
{
    if (s_background) return false;
    void* surface = SDL_GetPointerProperty(SDL_GetWindowProperties(s_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
    if (!surface) return false;   // the surface is already gone; the background event comes soon
    if (s_swapchain && surface == s_swapchainSurface) return true;
    // at most 4 tries a second: a failed try costs DXVK a Vulkan surface and a log line
    const uint64_t now = Host_Counter();
    if (s_lastSwapchainTry && now - s_lastSwapchainTry < Host_CounterFreq() / 4) return false;
    s_lastSwapchainTry = now;
    return AndroidNewSwapChain(surface);
}
#endif

bool Video_Init()
{
    LogPlatform();
    std::atomic<int> ready{ 0 };
    std::thread(WindowThread, &ready).detach();
    while (ready == 0) std::this_thread::yield();
    if (ready < 0)
    {
        s_initError = VideoInitError::Window;
#ifdef __ANDROID__
        s_initErrorText = TRF("Could not open the game window: {0}", { s_initErrorText });
#else
        s_initErrorText = "Could not open the game window: " + s_initErrorText;
#endif
        return false;
    }

    UINT flags = 0;
#ifdef _WIN32
    // BKR_D3D_DEBUG=1 writes the messages of the D3D11 debug layer to the log. It needs the
    // optional Windows feature "Graphics Tools".
    const bool debugLayer = getenv("BKR_D3D_DEBUG") != nullptr;
    if (debugLayer) flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    // Selection of the graphics card. On a laptop with two cards, the default card of the system
    // is frequently the integrated card, which can be too slow for high resolutions. Thus the
    // program asks DXGI for the high-performance card, or for the minimum-power card if "Graphics
    // card" is set to "Power saving". NvOptimusEnablement and AmdPowerXpressRequestHighPerformance
    // in main.cpp tell the drivers the same. BKR_ADAPTER=<n> selects adapter n of the system. The
    // log lists all adapters.
    IDXGIAdapter1* chosen = nullptr;
#ifdef __ANDROID__
    // a crash or a hang in DXVK or the driver from here on leaves the marker for the next start
    GpuDriver_MarkStarting();
#endif
    {
        const char* want = getenv("BKR_ADAPTER");
        IDXGIFactory1* f = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)))
        {
            auto describe = [](IDXGIAdapter1* a) {
                DXGI_ADAPTER_DESC1 d;
                a->GetDesc1(&d);
                const std::u8string n = std::filesystem::path((const wchar_t*)d.Description).u8string();
                return std::format("{} ({} MB, {})", (const char*)n.c_str(), d.DedicatedVideoMemory >> 20,
                                   (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) ? "software" : "hardware");
            };
            IDXGIAdapter1* a = nullptr;
            for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++)
            {
                LOG_INFO("DXGI adapter {}: {}", i, describe(a));
                if (want && (int)i == atoi(want) && !chosen) chosen = a;
                else a->Release();
            }
#ifdef _WIN32
            IDXGIFactory6* f6 = nullptr;
            if (!chosen && SUCCEEDED(f->QueryInterface(__uuidof(IDXGIFactory6), (void**)&f6)))
            {
                const bool saving = g_config.gpuPowerSaving;
                if (SUCCEEDED(f6->EnumAdapterByGpuPreference(0, saving ? DXGI_GPU_PREFERENCE_MINIMUM_POWER : DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                             __uuidof(IDXGIAdapter1), (void**)&a)))
                {
                    DXGI_ADAPTER_DESC1 d;
                    a->GetDesc1(&d);
                    if (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) a->Release();   // never prefer a software renderer
                    else { chosen = a; LOG_INFO("DXGI: {} GPU: {}", saving ? "power-saving" : "high-performance", describe(a)); }
                }
                f6->Release();
            }
#endif
            f->Release();
        }
    }
#ifdef __ANDROID__
    // A phone GPU can lack features of level 11_0 (tessellation, the first instance of indirect
    // draws). The renderer uses nothing of 11_0 that 10_1 does not have. DXVK takes shader model
    // 5.0 code on a 10_1 device too: it checks the shader model (4.0 to 5.0), not the level.
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1 };
    HRESULT hr = D3D11CreateDevice(chosen, chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, levels,
                                   (UINT)std::size(levels), D3D11_SDK_VERSION, &g_device, &fl, &g_ctx);
#else
    HRESULT hr = D3D11CreateDevice(chosen, chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, &fl, 1,
                                   D3D11_SDK_VERSION, &g_device, nullptr, &g_ctx);
#endif
    if (chosen) chosen->Release();
    if (FAILED(hr))
    {
        LOG_ERROR("D3D11CreateDevice failed {:08x}", (uint32_t)hr);
        s_initError = VideoInitError::Device;
        return false;
    }
#ifdef _WIN32
    if (debugLayer && SUCCEEDED(g_device->QueryInterface(__uuidof(ID3D11InfoQueue), (void**)&s_infoQueue)))
        LOG_INFO("D3D11 debug layer on");
#endif
    IDXGIDevice* dxgiDev = nullptr;
    g_device->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev);
    IDXGIAdapter* adapter = nullptr;
    dxgiDev->GetAdapter(&adapter);
    IDXGIFactory2* factory = nullptr;
    adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&factory);
    DXGI_ADAPTER_DESC ad;
    adapter->GetDesc(&ad);
    char name[128] = {};
    for (int i = 0; i < 127 && ad.Description[i]; i++) name[i] = ad.Description[i] < 128 ? (char)ad.Description[i] : '?';
    LOG_INFO("D3D11 adapter: {} (feature level {:x})", name, (uint32_t)g_device->GetFeatureLevel());
    s_adapterName = name;
#ifdef __ANDROID__
    LOG_INFO("D3D11: DXVK gives feature level {}, vendor {:04x}, device {:04x}, {} MB of GPU memory",
             fl == D3D_FEATURE_LEVEL_11_0 ? "11_0" : fl == D3D_FEATURE_LEVEL_10_1 ? "10_1" : "other", ad.VendorId, ad.DeviceId,
             (uint64_t)(ad.DedicatedVideoMemory + ad.SharedSystemMemory) >> 20);
    LogVulkanDriver(adapter);
#endif

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = 0;
    sd.Height = 0;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChainForHwnd(g_device, (HWND)s_nativeWindow, &sd, nullptr, nullptr, &s_swapchain);
#ifdef __ANDROID__
    // The app went to the background during the start, so the window has no surface. The first
    // frame in the foreground makes the swap chain (AndroidReadyToPresent).
    if (FAILED(hr) && (s_background || !SDL_GetPointerProperty(SDL_GetWindowProperties(s_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr)))
    {
        LOG_WARN("video: no swap chain yet ({:08x}): the app is in the background", (uint32_t)hr);
        s_swapchain = nullptr;
        hr = S_OK;
    }
#endif
    if (FAILED(hr))
    {
        LOG_ERROR("CreateSwapChainForHwnd failed {:08x}", (uint32_t)hr);
        s_initError = VideoInitError::Device;
        return false;
    }
    factory->MakeWindowAssociation((HWND)s_nativeWindow, DXGI_MWA_NO_ALT_ENTER);
    factory->Release();
    adapter->Release();
    dxgiDev->Release();
#ifdef __ANDROID__
    if (s_swapchain)
    {
        CreateBackbufferRTV();
        s_swapchainSurface = SDL_GetPointerProperty(SDL_GetWindowProperties(s_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
    }
#else
    CreateBackbufferRTV();
#endif

    ID3DBlob* vs = Compile(kBlitHLSL, "vs", "vs_5_0");
    ID3DBlob* ps = Compile(kBlitHLSL, "ps", "ps_5_0");
    if (!vs || !ps)
    {
        LOG_ERROR("present shaders failed to compile");
        s_initError = VideoInitError::Shaders;
#ifdef __ANDROID__
        s_initErrorText = TR("Could not compile the shaders that show the picture. Details are in MyRecompAgents.log.");
#else
        s_initErrorText = "Could not compile the shaders that show the picture. Details are in MyRecompAgents.log.";
#endif
        return false;
    }
    g_device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &s_blitVS);
    g_device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &s_blitPS);
    vs->Release();
    ps->Release();
    D3D11_SAMPLER_DESC smp{};
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    g_device->CreateSamplerState(&smp, &s_linearSampler);
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = 48;
    bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_device->CreateBuffer(&bd, nullptr, &s_blitCB);
    D3D11_RASTERIZER_DESC rs{};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;
    g_device->CreateRasterizerState(&rs, &s_blitRS);
    D3D11_BLEND_DESC bs{};
    bs.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_device->CreateBlendState(&bs, &s_blitBS);
    D3D11_DEPTH_STENCIL_DESC ds{};
    g_device->CreateDepthStencilState(&ds, &s_blitDS);
    Overlay_Init(s_window, g_device, g_ctx);
    return true;
}

// Time between presented frames, for the status line's frame-time percentiles: an average
// frame rate hides stutter, a 99th percentile and the worst frame do not.
static std::mutex s_ftMutex;
static std::vector<float> s_frameTimes;   // ms between presents since the last report
static uint64_t s_lastPresent = 0;

void Video_FrameTimeStats(float& p50, float& p99, float& worst, int& count, int& hitches)
{
    std::vector<float> v;
    {
        std::lock_guard l(s_ftMutex);
        v.swap(s_frameTimes);
    }
    count = (int)v.size();
    hitches = 0;
    if (v.empty()) { p50 = p99 = worst = 0; return; }
    std::sort(v.begin(), v.end());
    p50 = v[v.size() / 2];
    p99 = v[std::min(v.size() - 1, v.size() * 99 / 100)];
    worst = v.back();
    for (float t : v) hitches += t > p50 * 1.5f ? 1 : 0;   // frames that took 1.5x the usual time
}

// The debug layer's messages since the last call (BKR_D3D_DEBUG), each kind at most 3 times.
static void LogDebugLayer()
{
#ifdef _WIN32
    if (!s_infoQueue) return;
    static std::map<int, int> seen;
    const UINT64 n = s_infoQueue->GetNumStoredMessages();
    for (UINT64 i = 0; i < n; i++)
    {
        SIZE_T len = 0;
        s_infoQueue->GetMessage(i, nullptr, &len);
        std::vector<char> buf(len);
        D3D11_MESSAGE* m = (D3D11_MESSAGE*)buf.data();
        if (FAILED(s_infoQueue->GetMessage(i, m, &len)) || m->Severity == D3D11_MESSAGE_SEVERITY_INFO) continue;
        if (seen[m->ID]++ < 3) LOG_WARN("D3D11 debug layer: severity {} id {}: {}", (int)m->Severity, (int)m->ID, m->pDescription);
    }
    s_infoQueue->ClearStoredMessages();
#endif
}

void Video_Present(ID3D11ShaderResourceView* srv, float u0, float v0, float u1, float v1)
{
#ifdef __ANDROID__
    std::unique_lock presentLock(s_presentMutex);
    if (!AndroidReadyToPresent())
    {
        // Nothing is shown. The renderer's GPU frame timer still ends its frame, and the time
        // in the background does not count as a frame.
        if (s_beforePresent) s_beforePresent();
        s_lastPresent = 0;
        return;
    }
#endif
    LogDebugLayer();
    {
        uint64_t now = Host_Counter();
        if (s_lastPresent)
        {
            float ms = (float)((double)(now - s_lastPresent) * 1000.0 / (double)Host_CounterFreq());
            std::lock_guard l(s_ftMutex);
            if (s_frameTimes.size() < 100000) s_frameTimes.push_back(ms);
        }
        s_lastPresent = now;
    }
    if (s_resized.exchange(false))
    {
#ifdef __ANDROID__
        // A new swap chain, not ResizeBuffers: DXVK 3.1.1 gives the old size to its presenter
        // there, and then keeps the old Vulkan swap chain after the first resize (split screen).
        if (!AndroidNewSwapChain(s_swapchainSurface))
        {
            if (s_beforePresent) s_beforePresent();
            s_lastPresent = 0;
            return;   // AndroidReadyToPresent tries again at the next frame
        }
#else
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (s_backbufferRTV) s_backbufferRTV->Release();
        s_swapchain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
        CreateBackbufferRTV();
#endif
    }
    float w = (float)s_clientW, h = (float)s_clientH;
    ID3D11RenderTargetView* target = s_backbufferRTV;
    if (Overlay_ShotPending() && (s_minimized || w < 64))
    {
        if (!s_shotTex)
        {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = 1280; td.Height = 720; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.BindFlags = D3D11_BIND_RENDER_TARGET;
            g_device->CreateTexture2D(&td, nullptr, &s_shotTex);
            g_device->CreateRenderTargetView(s_shotTex, nullptr, &s_shotRTV);
        }
        target = s_shotRTV;
        w = 1280;
        h = 720;
    }
    srv = PostFx_Apply(srv, u0, v0, u1, v1);   // FXAA, sharpening (screenshots include them)
    ScreenshotFrame(srv, u0, v0, u1, v1);   // sets its own target and viewport
    D3D11_VIEWPORT vp{ 0, 0, w, h, 0, 1 };
    g_ctx->RSSetViewports(1, &vp);
    float black[4] = { 0, 0, 0, 1 };
    g_ctx->OMSetRenderTargets(1, &target, nullptr);
    g_ctx->ClearRenderTargetView(target, black);
    if (srv)
    {
        // letterbox to target aspect
        float aspect = PictureAspect();
        float dw = w, dh = h;
        if (w / h > aspect) dw = h * aspect;
        else dh = w / aspect;
        DrawPicture(srv, u0, v0, u1, v1, w, h, (w - dw) / 2, (h - dh) / 2, dw, dh);
    }
    if (srv && Video_WindowShots() && target == s_backbufferRTV && Input_ShotPending())
    {
        ID3D11Resource* bb = nullptr;
        target->GetResource(&bb);
        D3D11_TEXTURE2D_DESC bd;
        ((ID3D11Texture2D*)bb)->GetDesc(&bd);
        D3D11_TEXTURE2D_DESC cd{};
        if (s_winShot) s_winShot->GetDesc(&cd);
        if (!s_winShot || cd.Width != bd.Width || cd.Height != bd.Height)
        {
            if (s_winShot) s_winShot->Release();
            s_winShot = nullptr;
            bd.BindFlags = 0;
            bd.MiscFlags = 0;
            g_device->CreateTexture2D(&bd, nullptr, &s_winShot);
        }
        if (s_winShot) g_ctx->CopyResource(s_winShot, bb);
        bb->Release();
    }
    Overlay_Render(w, h);   // in-game settings, drawn over the game while it keeps running
    if (s_beforePresent) s_beforePresent();
    const uint64_t presentStart = Host_Counter();
    HRESULT hr = s_swapchain->Present(g_videoConfig.vsync ? 1 : 0, 0);
    s_presentBlockMs = (double)(Host_Counter() - presentStart) * 1000.0 / (double)Host_CounterFreq();
#ifdef __ANDROID__
    // A lost or out-of-date surface makes Present fail or return DXGI_STATUS_OCCLUDED, and DXVK
    // tries to make a new Vulkan swap chain itself. After 60 presents in a row without a picture
    // (about one second), the program makes a new swap chain, which also gets a new Vulkan surface.
    if (FAILED(hr) || hr == DXGI_STATUS_OCCLUDED)
    {
        if (++s_presentsNotShown == 60)
        {
            LOG_WARN("video: 60 presents in a row showed nothing ({:08x}); making a new swap chain", (uint32_t)hr);
            s_swapchainSurface = nullptr;
        }
    }
    else
    {
        s_presentsNotShown = 0;
        // the first picture is on the screen: the GPU driver works (android/gpu_driver.h)
        static bool s_markedStarted = false;
        if (!s_markedStarted)
        {
            s_markedStarted = true;
            GpuDriver_MarkStarted();
        }
    }
#endif
    if (FAILED(hr))
    {
        HRESULT why = g_device->GetDeviceRemovedReason();
        bool logIt = true;
#ifdef __ANDROID__
        // without a surface every frame fails: log only some of them
        static int s_failLogs = 0;
        logIt = ++s_failLogs <= 10 || s_failLogs % 600 == 0;
#endif
        if (logIt) LOG_ERROR("Present failed {:08x} (device removed reason {:08x})", (uint32_t)hr, (uint32_t)why);
        // A lost device does not come back, and every later D3D call fails or returns null
        // objects (the renderer would crash on them). Stop with a clear message instead.
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || FAILED(why))
        {
            const char* what = why == DXGI_ERROR_DEVICE_HUNG ? "stopped responding (device hung)"
                             : why == DXGI_ERROR_DEVICE_RESET ? "was reset"
                             : why == DXGI_ERROR_DRIVER_INTERNAL_ERROR ? "reported an internal error"
                             : "was removed or restarted";
#ifdef __ANDROID__
            Fatal(std::format("The GPU ({}) {}, error {:08x}.\n\nThe game has to close; anything not saved is lost. "
                              "Details are in MyRecompAgents.log.", s_adapterName, what, (uint32_t)why));
#else
            Fatal(std::format("The graphics card ({}) {}, error {:08x}.\n\nThe game has to close; anything not saved is lost. "
                              "Updating the graphics driver may help. Details are in MyRecompAgents.log.", s_adapterName, what, (uint32_t)why));
#endif
        }
    }
}

bool Video_WindowClosed() { return s_closed; }
bool Video_HasFocus() { return s_focused; }

static void PushUserEvent(Uint32 type, Sint32 code)
{
    if (!s_window || !type) return;
    SDL_Event e{};
    e.type = type;
    e.user.code = code;
    SDL_PushEvent(&e);
}
void Video_SetFullscreen(bool on) { PushUserEvent(s_evtFullscreen, on ? 1 : 0); }
void Video_SetWindowSize(int w, int h) { PushUserEvent(s_evtWindowSize, (Sint32)((std::min(w, 0x7FFF) << 16) | std::min(h, 0xFFFF))); }
void* Video_Window() { return s_window; }
