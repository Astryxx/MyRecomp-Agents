// Window (SDL3), D3D11 device and presentation. The window lives on its own thread, which
// also runs SDL's event loop (window, keyboard, mouse and gamepad events); the D3D11 swap
// chain presents into it from the render thread.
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
#include <mutex>
#include <vector>

#include <SDL3/SDL.h>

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
#endif

VideoConfig g_videoConfig;
ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_ctx = nullptr;

static SDL_Window* s_window = nullptr;
static void* s_nativeWindow = nullptr;   // what the swap chain presents to (HWND on Windows)
static IDXGISwapChain1* s_swapchain = nullptr;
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

void Video_PictureSize(int& w, int& h)
{
    float cw = (float)s_clientW, ch = (float)s_clientH;
    float aspect = g_videoConfig.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f;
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

static float PictureAspect() { return g_videoConfig.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f; }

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
// The game picture without the overlay, at the internal resolution (the XFB copy's height)
// and the shown aspect (16:9 or 4:3), saved as PNG in "screenshots" next to the exe. The GPU
// copy is read a frame or more later and the PNG is written on its own thread, so taking one
// doesn't stall the game.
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
    const fs::path dir = Paths_Data() / "screenshots";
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
    // Closing the window quits. Saves are written to the host NAND as the game issues
    // them, so there is nothing to flush; exit directly rather than running teardown while
    // guest/GX/audio threads are mid-operation.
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
            bool on = !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN);
            SDL_SetWindowFullscreen(s_window, on);
            g_config.fullscreen = on;
        }
        else if (e.key.scancode == SDL_SCANCODE_F1)
            Overlay_Toggle();
        else if (e.key.scancode == SDL_SCANCODE_A && (e.key.mod & SDL_KMOD_CTRL) && (e.key.mod & SDL_KMOD_SHIFT))
            AudioOut_RequestCapture();   // F1 > Audio > Report a sound problem
        break;
    default:
        if (e.type == s_evtFullscreen) SDL_SetWindowFullscreen(s_window, e.user.code != 0);
        else if (e.type == s_evtWindowSize && !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN))
            SDL_SetWindowSize(s_window, e.user.code >> 16, e.user.code & 0xFFFF);
        break;
    }
}

static void WindowThread(std::atomic<int>* ready)
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");   // focus is checked by the input code
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_WII, "0");   // Wii Remotes are ours (input/wiimote_real.cpp), not a gamepad
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
    {
        LOG_ERROR("SDL video init failed: {}", SDL_GetError());
        *ready = -1;
        return;
    }
    s_evtFullscreen = SDL_RegisterEvents(2);
    s_evtWindowSize = s_evtFullscreen + 1;
    SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (g_videoConfig.fullscreen) flags |= SDL_WINDOW_FULLSCREEN;
    s_window = SDL_CreateWindow("MyRecomp - Agents", g_videoConfig.windowWidth, g_videoConfig.windowHeight, flags);
    if (!s_window)
    {
        LOG_ERROR("SDL_CreateWindow failed: {}", SDL_GetError());
        *ready = -1;
        return;
    }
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

bool Video_Init()
{
    LogPlatform();
    std::atomic<int> ready{ 0 };
    std::thread(WindowThread, &ready).detach();
    while (ready == 0) std::this_thread::yield();
    if (ready < 0) return false;

    UINT flags = 0;
#ifdef _DEBUG
    flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    // Which GPU: on a laptop with an integrated GPU and a dedicated one, the system default is
    // often the integrated one (the display is wired to it), and the game then stutters at
    // higher resolutions (a tester's laptop, Intel UHD + RTX 3050). So ask DXGI for the high
    // performance GPU, as games do, or the minimum-power one with the "Graphics card: Power
    // saving" setting. Main.cpp's NvOptimusEnablement / AmdPowerXpressRequestHighPerformance
    // ask the drivers for the dedicated GPU too. BKR_ADAPTER=<n> renders on adapter n of the
    // system's list instead. Every adapter is listed in the log.
    IDXGIAdapter1* chosen = nullptr;
    {
        const char* want = getenv("BKR_ADAPTER");
        IDXGIFactory1* f = nullptr;
        if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)&f)))
        {
            auto describe = [](IDXGIAdapter1* a) {
                DXGI_ADAPTER_DESC1 d;
                a->GetDesc1(&d);
                char n[128];
                WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, n, sizeof(n), nullptr, nullptr);
                return std::format("{} ({} MB, {})", n, d.DedicatedVideoMemory >> 20,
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
    HRESULT hr = D3D11CreateDevice(chosen, chosen ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, &fl, 1,
                                   D3D11_SDK_VERSION, &g_device, nullptr, &g_ctx);
    if (chosen) chosen->Release();
    if (FAILED(hr))
    {
        LOG_ERROR("D3D11CreateDevice failed {:08x}", (uint32_t)hr);
        return false;
    }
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

    DXGI_SWAP_CHAIN_DESC1 sd{};
    sd.Width = 0;
    sd.Height = 0;
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = factory->CreateSwapChainForHwnd(g_device, (HWND)s_nativeWindow, &sd, nullptr, nullptr, &s_swapchain);
    if (FAILED(hr))
    {
        LOG_ERROR("CreateSwapChainForHwnd failed {:08x}", (uint32_t)hr);
        return false;
    }
    factory->MakeWindowAssociation((HWND)s_nativeWindow, DXGI_MWA_NO_ALT_ENTER);
    factory->Release();
    adapter->Release();
    dxgiDev->Release();
    CreateBackbufferRTV();

    ID3DBlob* vs = Compile(kBlitHLSL, "vs", "vs_5_0");
    ID3DBlob* ps = Compile(kBlitHLSL, "ps", "ps_5_0");
    if (!vs || !ps)
    {
        LOG_ERROR("present shaders failed to compile");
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

void Video_Present(ID3D11ShaderResourceView* srv, float u0, float v0, float u1, float v1)
{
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
        g_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        if (s_backbufferRTV) s_backbufferRTV->Release();
        s_swapchain->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
        CreateBackbufferRTV();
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
    if (FAILED(hr))
    {
        HRESULT why = g_device->GetDeviceRemovedReason();
        LOG_ERROR("Present failed {:08x} (device removed reason {:08x})", (uint32_t)hr, (uint32_t)why);
        // A lost device does not come back, and every later D3D call fails or returns null
        // objects (the renderer would crash on them). Stop with a clear message instead.
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || FAILED(why))
        {
            const char* what = why == DXGI_ERROR_DEVICE_HUNG ? "stopped responding (device hung)"
                             : why == DXGI_ERROR_DEVICE_RESET ? "was reset"
                             : why == DXGI_ERROR_DRIVER_INTERNAL_ERROR ? "reported an internal error"
                             : "was removed or restarted";
            Fatal(std::format("The graphics card ({}) {}, error {:08x}.\n\nThe game has to close; anything not saved is lost. "
                              "Updating the graphics driver may help. Details are in MyRecompAgents.log.", s_adapterName, what, (uint32_t)why));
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
