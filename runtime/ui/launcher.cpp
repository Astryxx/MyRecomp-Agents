// Launcher shown on every start: game data status (install / repair from the disc image,
// full file check), settings, and Play. Its own small window and D3D11 device; both are
// gone before the game creates its window.
// Android: a full-screen page for touch. The game code comes from the PC program (a .mrmodule
// file chosen with "Import game code...", or in the exchange folder), because the phone cannot
// build it. The tester may have no PC connection at all: everything works with files that reach
// the phone by download, and bug reports leave through Android's save dialog.
#include "i18n.h"
#include "../kernel/paths.h"
#include "../update_check.h"
#include "settings_ui.h"
#include "ui_shot.h"
#include "../config.h"
#include "../install/install.h"
#include "../install/verify.h"
#include "../gx/video.h"
#include "../log.h"
#include "../region.h"
#include "../install_ui.h"
#include "../kernel/host.h"
#include "../module/module.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_sdl3.h>

#include <atomic>
#include <d3d11.h>
#include <dxgi.h>
#include <cstring>
#include <filesystem>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef __ANDROID__
#include "../android/gpu_driver.h"
#include "../bug_report.h"
#include "../gx/thread_stack.h"
#endif

namespace fs = std::filesystem;


namespace
{
ID3D11Device* s_dev = nullptr;
ID3D11DeviceContext* s_ctx = nullptr;
IDXGISwapChain* s_swap = nullptr;
ID3D11RenderTargetView* s_rtv = nullptr;
bool s_quit = false;
bool s_resize = false;
bool s_progressCancel = true;   // the progress page shows Cancel
SDL_Window* s_window = nullptr;
void CreateRTV();

#ifdef __ANDROID__
// ---- Android: the app in the background ----
// In the background Android destroys the window's surface (its ANativeWindow), and the swap chain
// keeps a Vulkan surface on the old one. This thread pumps the events and also presents. From the
// pause until the app comes back, SDL blocks it in the pump (Android_PumpEvents, called by
// SDL_PollEvent), so the launcher presents nothing in the background and needs no event watch,
// unlike the game's render thread (gx/video.cpp). Before each present, the launcher reads SDL's
// current surface: with no surface it draws nothing, and for a new surface it makes a new swap chain.
DXGI_SWAP_CHAIN_DESC s_swapDesc{};   // the description of the first swap chain, for new ones
void* s_swapSurface = nullptr;       // the ANativeWindow that the swap chain is for
int s_presentsNotShown = 0;          // presents in a row that showed nothing
uint64_t s_lastSwapTry = 0;          // Host_Counter() of the last try that failed

void* WindowSurface()
{
    return SDL_GetPointerProperty(SDL_GetWindowProperties(s_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr);
}

// Makes a new swap chain for the window's surface. The old swap chain goes first: DXVK frees its
// Vulkan swap chain and surface when the last reference goes, and a bound view keeps a reference.
bool NewSwapChain(void* surface)
{
    s_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (s_rtv) s_rtv->Release();
    s_rtv = nullptr;
    if (s_swap) s_swap->Release();
    s_swap = nullptr;
    IDXGIDevice* dxgiDev = nullptr;
    IDXGIAdapter* adapter = nullptr;
    IDXGIFactory* factory = nullptr;
    HRESULT hr = s_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev);
    if (SUCCEEDED(hr)) hr = dxgiDev->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory), (void**)&factory);
    if (SUCCEEDED(hr))
    {
        DXGI_SWAP_CHAIN_DESC sd = s_swapDesc;   // size 0 x 0: the window's size now
        hr = factory->CreateSwapChain(s_dev, &sd, &s_swap);
    }
    if (factory) factory->Release();
    if (adapter) adapter->Release();
    if (dxgiDev) dxgiDev->Release();
    if (FAILED(hr) || !s_swap)
    {
        static int s_logs = 0;
        if (++s_logs <= 10) LOG_WARN("launcher: no new swap chain for the window yet ({:08x})", (uint32_t)hr);
        s_swap = nullptr;
        return false;
    }
    CreateRTV();
    s_swapSurface = surface;
    s_presentsNotShown = 0;
    s_lastSwapTry = 0;
    LOG_INFO("launcher: new swap chain for the window's surface");
    return true;
}

// True when a frame can be presented now. Makes a new swap chain when SDL has a different surface
// (after the background) or when presenting kept failing.
bool ReadyToPresent()
{
    void* surface = WindowSurface();
    if (!surface) return false;   // the app is back, but Android has not made the new surface yet
    if (s_swap && surface == s_swapSurface) return true;
    // at most 4 tries a second: a failed try costs DXVK a Vulkan surface and a log line
    const uint64_t now = Host_Counter();
    if (s_lastSwapTry && now - s_lastSwapTry < Host_CounterFreq() / 4) return false;
    s_lastSwapTry = now;
    return NewSwapChain(surface);
}

// After a present: false when it showed nothing. A lost or old surface makes Present fail or
// return DXGI_STATUS_OCCLUDED. After 60 such presents in a row (about one second), the next frame
// makes a new swap chain, which also gets a new Vulkan surface (the surface can be new at the
// same address).
bool PresentShown(HRESULT hr)
{
    if (SUCCEEDED(hr) && hr != DXGI_STATUS_OCCLUDED)
    {
        s_presentsNotShown = 0;
        return true;
    }
    if (++s_presentsNotShown == 60)
    {
        LOG_WARN("launcher: 60 presents in a row showed nothing ({:08x}); making a new swap chain", (uint32_t)hr);
        s_swapSurface = nullptr;
    }
    return false;
}
#endif

// The window's size changed: the swap chain gets buffers of the new size.
void ResizeSwapChain()
{
#ifdef __ANDROID__
    // A new swap chain at the next present, not ResizeBuffers: DXVK 3.1.1 keeps the old Vulkan swap
    // chain after ResizeBuffers (the game does the same, gx/video.cpp).
    s_swapSurface = nullptr;
#else
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(s_window, &pw, &ph);
    if (pw > 0 && ph > 0 && !(SDL_GetWindowFlags(s_window) & SDL_WINDOW_MINIMIZED))   // keep the size while minimized
    {
        if (s_rtv) { s_rtv->Release(); s_rtv = nullptr; }
        s_swap->ResizeBuffers(0, 0, 0, DXGI_FORMAT_UNKNOWN, 0);
        CreateRTV();
    }
#endif
}

// The rectangle of the launcher's page, in ImGui coordinates
struct Page
{
    ImVec2 pos, size;
};

// Starts a launcher frame and returns its page: the whole window. Android: the sizes are in
// millimetres of the screen, for fingers (times F1 > System > Menu size), and the page is the
// safe area, away from a camera cut-out and rounded corners. A displaySize other than 0 x 0
// replaces the window's size (screenshots).
Page StartFrame(ImVec2 displaySize = ImVec2(0, 0))
{
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGuiIO& io = ImGui::GetIO();
    if (displaySize.x > 0 && displaySize.y > 0) io.DisplaySize = displaySize;
    Page page{ ImVec2(0, 0), io.DisplaySize };
#ifdef __ANDROID__
    ImGui::GetStyle().FontScaleMain = SettingsUI_TouchScale(SettingsUI_PixelsPerMm(s_window, io.DisplaySize.x));
    float safe[4];
    SettingsUI_SafeArea(s_window, io.DisplaySize.x, io.DisplaySize.y, safe);
    page = { ImVec2(safe[0], safe[1]), ImVec2(safe[2] - safe[0], safe[3] - safe[1]) };
#endif
    ImGui::NewFrame();
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    page.pos = ImVec2(origin.x + page.pos.x, origin.y + page.pos.y);
    return page;
}

// Draws the finished ImGui frame (after ImGui::Render) on the window and presents it. False when
// nothing is shown (Android: no surface, or the present failed). shotPath: saves the frame there
// first (test aid).
bool PresentFrame(const char* shotPath = nullptr)
{
#ifdef __ANDROID__
    if (!ReadyToPresent()) return false;
#endif
    const float clear[4] = { 0.06f, 0.06f, 0.05f, 1 };
    s_ctx->OMSetRenderTargets(1, &s_rtv, nullptr);
    s_ctx->ClearRenderTargetView(s_rtv, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (shotPath) UI_SaveBoundTarget(s_dev, s_ctx, shotPath);
    const HRESULT hr = s_swap->Present(1, 0);
#ifdef __ANDROID__
    const bool shown = PresentShown(hr);
    // the GPU driver works: no driver switch at the next start (gpu_driver.h)
    static bool s_started = false;
    if (shown && !s_started)
    {
        s_started = true;
        GpuDriver_MarkStarted();
    }
    return shown;
#else
    (void)hr;
    return true;
#endif
}

// One launcher frame showing install progress; false when the player cancels or closes.
bool DrawProgressFrame(const char* line, double fraction)
{
    SDL_Event e;
    bool cancel = false;
    while (SDL_PollEvent(&e))
    {
        ImGui_ImplSDL3_ProcessEvent(&e);
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) cancel = s_quit = true;
        else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) s_resize = true;
    }
    if (s_resize)
    {
        s_resize = false;
        ResizeSwapChain();
    }
    const Page page = StartFrame();
    ImGui::SetNextWindowPos(page.pos);
    ImGui::SetNextWindowSize(page.size);
    ImGui::Begin("install", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::Dummy(ImVec2(0, page.size.y * 0.35f));
    ImGui::TextWrapped("%s", line);
    ImGui::ProgressBar((float)fraction, ImVec2(-1, 0));
    if (s_progressCancel && ImGui::Button(TR("Cancel"))) cancel = true;
    ImGui::End();
    ImGui::Render();
    PresentFrame();   // the callers wait some milliseconds between frames
    return !cancel;
}

void CreateRTV()
{
    ID3D11Texture2D* bb = nullptr;
    s_swap->GetBuffer(0, IID_PPV_ARGS(&bb));
    s_dev->CreateRenderTargetView(bb, nullptr, &s_rtv);
    bb->Release();
}

struct State
{
    fs::path data;
    DataStatus status = DataStatus::Missing;
    std::string problem;
    std::string release;            // "USA (R6QE69)" once installed
    std::string releaseError;       // this build cannot play the installed release
    bool promptInstall = false;     // ask for the disc image after the window is shown
#ifdef __ANDROID__
    Gx_BigStackThread verifyThread;   // 8 MiB of stack as on Linux, not the 1 MiB of Android
#else
    std::thread verifyThread;
#endif
    VerifyProgress verify;
    std::atomic<bool> verifying{ false };
    std::string verifyResult;
    bool moduleOk = true;           // the game code is built for this PC (module/module.h)
    bool buildPending = false;      // build it once the window is up
    std::string moduleError;        // the last build failed
    std::string moduleNote;         // Android: what the last import of game code did
    std::string androidResult;      // PC: where the game code for Android is, or why its build failed
};

// the data folder: module/ (the game built for this PC) is there (kernel/paths.h)
fs::path DataRoot() { return Paths_Data(); }

void Check(State& st)
{
    st.status = Install_QuickCheck(st.data, st.problem);
    st.release.clear();
    st.releaseError.clear();
    if (st.status == DataStatus::Ok)
    {
        std::string id = Release_InstalledId(st.data);
        if (const GameRelease* r = Release_Find(id)) st.release = std::string(r->name) + " (" + id + ")";
        Region_Select(id, st.releaseError);
#ifndef BKR_STATIC_GAME
        if (st.releaseError.empty())
        {
            std::string why;
            st.moduleOk = Module_UpToDate(DataRoot(), st.data, why);
            if (!st.moduleOk)
            {
#ifdef __ANDROID__
                // the phone cannot build: a game code file from the PC in the drop folder
                LOG_INFO("launcher: no game code for this device ({})", why);
                std::string note;
                // module.cpp logs what it did in English; note is in the player's language
                if (Module_ImportFromDropFolder(DataRoot(), st.data, note)) st.moduleOk = Module_UpToDate(DataRoot(), st.data, why);
                if (!note.empty()) st.moduleNote = note;
#else
                LOG_INFO("launcher: game code needs building ({})", why);
                st.buildPending = true;
#endif
            }
        }
#endif
    }
    LOG_INFO("launcher: game data {} {}", st.data.string(),
             st.status == DataStatus::Ok ? "ok" : st.status == DataStatus::Missing ? "not installed" : "damaged: " + st.problem);
}

void StartVerify(State& st)
{
    if (st.verifying) return;
    if (st.verifyThread.joinable()) st.verifyThread.join();
    st.verify.cancel = false;
    st.verifying = true;
    st.verifyResult.clear();
    auto check = [&st] {
        std::string problem;
        DataStatus r = Install_FullCheck(st.data, st.verify, problem);
        if (st.verify.cancel) st.verifyResult = TR("Check canceled.");
        else if (r == DataStatus::Ok) st.verifyResult = TR("All game files are intact.");
        else
        {
            st.verifyResult = TRF("Damaged: {0}", { problem });
            st.status = r;
            st.problem = problem;
        }
        st.verifying = false;
    };
#ifdef __ANDROID__
    st.verifyThread = Gx_BigStackThread(check, "file check");
#else
    st.verifyThread = std::thread(check);
#endif
}

// Runs Module_Build for the selected build target with the launcher showing the progress and
// note under it; false if it failed (error says why) or was canceled.
bool RunBuild(State& st, const char* note, std::string& error, bool& canceled)
{
    ModuleProgress progress;
    std::atomic<bool> done{ false };
    bool ok = false;
    std::thread worker([&] {
        ok = Module_Build(DataRoot(), st.data, progress, error);
        done = true;
    });
    uint64_t t0 = Host_Counter();
    while (!done)
    {
        int total = progress.total, n = progress.done;
        int secs = (int)((Host_Counter() - t0) / Host_CounterFreq());
        std::string line = progress.Stage();
        if (total) line += " " + TRF("{0} of {1} parts", { std::to_string(n), std::to_string(total) });
        line += " (" + std::to_string(secs / 60) + ":" + (secs % 60 < 10 ? "0" : "") + std::to_string(secs % 60) + ")";
        line += "\n\n" + std::string(note);
        if (!DrawProgressFrame(line.c_str(), total ? (double)n / total : 0.0)) progress.cancel = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
    }
    worker.join();
    canceled = progress.cancel;
    return ok;
}

// Builds the game code for this PC with the launcher showing the progress; false if it
// failed (the player was told why) or was canceled.
bool BuildModule(State& st)
{
    std::string error;
    bool canceled = false;
    const bool ok = RunBuild(st,
                             TR("The launcher compiles the game from your disc data. It does this only at the first "
                                "start and after an update. This takes about one minute on most PCs."),
                             error, canceled);
    st.moduleOk = ok;
    st.moduleError = ok ? "" : error;
    if (!ok && !canceled)
    {
        LOG_ERROR("launcher: building the game failed: {}", error);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MyRecomp - Agents", (TR("Could not build the game for your PC:") + std::string("\n\n") + error).c_str(),
                                 s_window);
    }
    return ok;
}

#ifndef __ANDROID__
// PC: builds the game code of the Android version (a .mrmodule file) with the launcher showing
// the progress, then tells where the file is. Windows also opens its folder.
void BuildAndroid(State& st)
{
    Module_SetBuildTarget("android-arm64");
    std::string error;
    bool canceled = false;
    const bool ok = RunBuild(st,
                             TR("The launcher builds the game code for the Android version from your disc data. This "
                                "takes about one minute on most PCs."),
                             error, canceled);
    Module_SetBuildTarget("host");
    st.androidResult.clear();
    if (ok)
    {
        const fs::path file = Module_AndroidFilePath(DataRoot());
        LOG_INFO("launcher: game code for Android: {}", file.string());
        st.androidResult = TRF("The game code for Android is ready:\n{0}", { file.string() });
#ifdef _WIN32
        std::string url = "file:///" + std::string((const char*)file.parent_path().u8string().c_str());
        for (auto& ch : url) if (ch == '\\') ch = '/';
        if (!SDL_OpenURL(url.c_str())) LOG_WARN("opening {} failed: {}", url, SDL_GetError());
#endif
    }
    else if (!canceled)
    {
        LOG_ERROR("launcher: building the game code for Android failed: {}", error);
        st.androidResult = TRF("Building the game code for Android failed: {0}", { error });
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MyRecomp - Agents",
                                 (TR("Could not build the game code for Android:") + std::string("\n\n") + error).c_str(), s_window);
    }
}
#endif

// Installs from a disc image into dest (a new install) or over the damaged data.
void RunInstall(State& st, const std::string& isoPath, const fs::path& installDest)
{
    fs::path dest = st.status == DataStatus::Missing ? installDest : st.data;
    std::string image = isoPath;
#ifdef __ANDROID__
    if (image.empty()) image = Install_FindImage(Host_DropFolder());   // a disc image copied to the drop folder
#endif
    if (InstallUI_Run(s_window, dest, image, st.status == DataStatus::Corrupt ? st.problem : "", DrawProgressFrame))
        st.data = dest;
    Check(st);
}

#ifdef __ANDROID__
// Installs the game code from a .mrmodule file that the player selects with Android's file picker
// (any file: Android filters by MIME type, and a .mrmodule file has none)
void ImportModule(State& st)
{
    std::string file, error;
    if (!SettingsUI_PickFile(s_window, file)) return;
    // one frame while the file is copied (no Cancel: the copy takes some seconds at most)
    s_progressCancel = false;
    DrawProgressFrame(TR("Installing the game code..."), 0.0);
    s_progressCancel = true;
    if (Module_Import(DataRoot(), st.data, file, error))
    {
        std::string why;
        st.moduleOk = Module_UpToDate(DataRoot(), st.data, why);
        if (!st.moduleOk) LOG_WARN("launcher: the imported game code does not fit ({})", why);
        // why is English, for the log; the player gets the text of module.cpp for a key that does not fit
        st.moduleNote = st.moduleOk ? "" : TR("This game code file does not fit this version of MyRecomp - Agents or the "
                                              "installed game data. Use the same version of the program on the PC and on "
                                              "this device, and make the game code again.");
        return;
    }
    LOG_ERROR("launcher: importing the game code failed (the reason is above)");   // error is in the player's language
    st.moduleNote = error;
    // one message box at a time (SDL's Java message box has one shared result)
    Host_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "MyRecomp - Agents", (TR("Could not install the game code:") + std::string("\n\n") + error).c_str());
}
#endif

#ifndef __ANDROID__
// First run (kernel/paths.h): where the game keeps its data, chosen before anything big is there.
// installDest follows the choice.
void DrawDataFolderChoice(State& st, fs::path& installDest)
{
    static std::string s_error;
    bool portable = Paths_Portable();
    if (ImGui::Checkbox(TR("Portable install"), &portable))
    {
        if (Paths_SetPortable(portable, s_error))
        {
            s_error.clear();
            installDest = Paths_Data() / "game" / "extracted" / "DATA";
            st.data = installDest;
            Check(st);
        }
    }
    if (ImGui::BeginItemTooltip())
    {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
        ImGui::TextUnformatted(TR("Keeps the settings, the saves and the installed game (2.2 GB) in this folder. You can "
                                  "then move or copy the folder to a USB drive or a different PC. If this option is off, the "
                                  "data goes to your user folder (AppData). This option is available only before the first "
                                  "installation."));
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%s", portable ? TR("(settings, saves and game data in this folder)") : TR("(settings, saves and game data in AppData)"));
    if (!s_error.empty()) ImGui::TextColored(ImVec4(0.90f, 0.40f, 0.30f, 1), "%s", s_error.c_str());
}

void DrawHome(State& st, bool& play, const std::string& isoPath, fs::path& installDest)
{
    ImGui::Spacing();
    const ImVec4 green(0.45f, 0.80f, 0.40f, 1), red(0.90f, 0.40f, 0.30f, 1);
    const bool firstSetup = st.status == DataStatus::Missing && Paths_FirstRun();
    switch (st.status)
    {
    case DataStatus::Ok: ImGui::TextColored(green, TR("Game data installed: %s"), st.release.c_str()); break;
    case DataStatus::Missing:
        if (firstSetup) ImGui::TextColored(green, "%s", TR("To play, install the game from your disc image."));
        else ImGui::TextColored(red, "%s", TR("Game data not installed"));
        break;
    case DataStatus::Corrupt: ImGui::TextColored(red, TR("Game data damaged: %s"), st.problem.c_str()); break;
    }
    if (!st.releaseError.empty()) ImGui::TextColored(red, "%s", st.releaseError.c_str());
    else if (st.status == DataStatus::Ok && !st.moduleOk)
        ImGui::TextColored(red, "%s", st.moduleError.empty() ? TR("The game is not built for this PC yet.")
                                                            : TRF("Building the game failed: {0}", { st.moduleError }).c_str());
    ImGui::TextDisabled("%s", st.data.string().c_str());
    if (firstSetup) DrawDataFolderChoice(st, installDest);
    // a newer release, or a download in progress / ready / failed (also after a failed install
    // at start, when the check itself may not have run)
    const InstallState installState = Update_InstallGet().state;
    if (Update_ShouldNotify() || installState != InstallState::Idle)
    {
        ImGui::Spacing();
        if (Update_Get().state == UpdateState::Available)
            ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.35f, 1.0f), "%s", Update_Get().message.c_str());
        SettingsUI_DrawUpdateInstall();
        if (installState == InstallState::Idle)
        {
            ImGui::SameLine();
            if (ImGui::Button(TR("Skip this version"))) Update_SkipThisVersion();
            ImGui::SameLine();
            if (ImGui::Button(TR("Later"))) Update_Dismiss();
        }
    }
    ImGui::Spacing();

    bool ready = st.status == DataStatus::Ok && st.releaseError.empty() && !st.verifying;
    if (ready && !st.moduleOk)
    {
        if (ImGui::Button(("  " + std::string(TR("Build the game")) + "  ").c_str(), ImVec2(ImGui::GetFontSize() * 10, ImGui::GetFontSize() * 2.4f))) BuildModule(st);
        ready = false;
    }
    else if (st.status == DataStatus::Missing && !st.verifying)
    {
        if (ImGui::Button(("  " + std::string(TR("Install from disc image...")) + "  ").c_str(), ImVec2(0, ImGui::GetFontSize() * 2.4f))) RunInstall(st, isoPath, installDest);
    }
    else
    {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button(("  " + std::string(TR("Play")) + "  ").c_str(), ImVec2(ImGui::GetFontSize() * 10, ImGui::GetFontSize() * 2.4f))) play = true;
        ImGui::EndDisabled();
    }
    if (ready && !ImGui::IsAnyItemActive() && ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere(-1);

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Game data"));
    ImGui::BeginDisabled(st.verifying);
    if (ImGui::Button(st.status == DataStatus::Ok ? TR("Reinstall from disc image...") : TR("Install from disc image...")))
        RunInstall(st, isoPath, installDest);
    ImGui::SameLine();
    ImGui::BeginDisabled(st.status == DataStatus::Missing);
    if (ImGui::Button(TR("Check all game files"))) StartVerify(st);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (st.verifying)
    {
        uint64_t total = st.verify.total ? st.verify.total.load() : 1;
        ImGui::ProgressBar((float)((double)st.verify.done / total), ImVec2(ImGui::GetFontSize() * 20, 0), TR("Checking..."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) st.verify.cancel = true;
    }
    else if (!st.verifyResult.empty())
        ImGui::TextWrapped("%s", st.verifyResult.c_str());
    ImGui::TextDisabled("%s", TR("The installation reads your disc image (ISO, RVZ, WIA, WBFS). You do not need the image after "
                           "the installation."));

    // the Android version cannot compile: this PC builds its game code
    ImGui::Spacing();
    if (ImGui::CollapsingHeader(TR("Android")))
    {
        ImGui::TextWrapped("%s", TR("The Android version cannot build the game code. This button builds it here from your game "
                                    "data, as a .mrmodule file. Move the file to the phone, for example with a cloud drive, "
                                    "and select it there with Import game code... Use the same version of the program on "
                                    "the PC and on the phone."));
        ImGui::BeginDisabled(!(st.status == DataStatus::Ok && st.releaseError.empty() && !st.verifying));
        if (ImGui::Button(TR("Build game code for Android"))) BuildAndroid(st);
        ImGui::EndDisabled();
        if (!st.androidResult.empty()) ImGui::TextWrapped("%s", st.androidResult.c_str());
    }

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Controls"));
    ImGui::TextWrapped("%s", TR("Gamepad: left stick walks, right stick moves the pointer, A interacts, B runs (hold) or "
                       "cancels, LB jumps, RB centers the camera, X map, Y tasks, Back pause, Start casebook, "
                       "RT shakes the Wii Remote, D-pad gadgets and camera."));
    ImGui::TextWrapped("%s", TR("Keyboard and mouse: WASD walks, the mouse points (left click A, right click B), Space A, "
                       "Left Shift runs, Z jumps, C centers the camera, Esc or Tab pause, Enter casebook, M map, "
                       "T tasks, E shakes the Wii Remote, arrow keys D-pad, IJKL move the pointer."));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", TR("If you do not use the pointer, it leaves the screen after some seconds."));
    ImGui::TextDisabled("%s", TR("In game: F1 or both stick clicks open the settings. HOME (H, Guide, or Back + Start) asks "
                        "whether to quit. F2 resets the game."));
    ImGui::PopTextWrapPos();
}
#else
// Android: Play, the game data (from a disc image), the game code (from the PC program), a bug
// report, and this device's details. The disc image and the game code file can also be in the
// exchange folder (Host_DropFolder).
void DrawHomeAndroid(State& st, bool& play, const std::string& isoPath, fs::path& installDest)
{
    const ImVec4 green(0.45f, 0.80f, 0.40f, 1), red(0.90f, 0.40f, 0.30f, 1), orange(1.0f, 0.62f, 0.35f, 1.0f);
    const float big = ImGui::GetFontSize() * 2.4f;
    const bool dataOk = st.status == DataStatus::Ok && st.releaseError.empty();
    const bool ready = dataOk && st.moduleOk && !st.verifying;
    ImGui::Spacing();
    ImGui::PushTextWrapPos(0.0f);
    // the last session ended in a fatal error or a crash: ask for a bug report at the top, where a
    // screenshot shows it too
    if (Log_PreviousRunFailed())
    {
        ImGui::PushID("lastRun");
        const char* notice = TR("The game closed because of an error last time. Make a bug report and send it, so the error "
                                "can be fixed.");
        const char* label = TR("Make a bug report");
        const ImGuiStyle& style = ImGui::GetStyle();
        const float buttonW = ImGui::CalcTextSize(label).x + style.FramePadding.x * 2;
        const float textW = ImGui::GetContentRegionAvail().x - buttonW - style.ItemSpacing.x;
        const bool side = textW > ImGui::GetFontSize() * 12;   // the button next to the text, if it fits
        if (side)
        {
            ImGui::BeginGroup();
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + textW);
        }
        ImGui::TextColored(orange, "%s", notice);
        if (side)
        {
            ImGui::PopTextWrapPos();
            ImGui::EndGroup();
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(BugReport_Busy());
        if (ImGui::Button(label)) BugReport_Start(false);
        ImGui::EndDisabled();
        SettingsUI_BugReportCopy(false);
        ImGui::PopID();
        ImGui::Spacing();
    }
#ifdef __ANDROID__
    // the app changed the GPU driver setting because the last start crashed or hung
    if (!GpuDriver_LastStartNote().empty())
    {
        ImGui::TextColored(orange, "%s", GpuDriver_LastStartNote().c_str());
        ImGui::Spacing();
    }
#endif
    ImGui::BeginDisabled(!ready);
    if (ImGui::Button(("  " + std::string(TR("Play")) + "  ").c_str(), ImVec2(ImGui::GetFontSize() * 10, big))) play = true;
    ImGui::EndDisabled();
    // no update notice: the update check does not work on Android (no HTTP client)

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Game data"));
    switch (st.status)
    {
    case DataStatus::Ok: ImGui::TextColored(green, TR("Game data installed: %s"), st.release.c_str()); break;
    case DataStatus::Missing: ImGui::TextColored(red, "%s", TR("Game data not installed")); break;
    case DataStatus::Corrupt: ImGui::TextColored(red, TR("Game data damaged: %s"), st.problem.c_str()); break;
    }
    if (!st.releaseError.empty()) ImGui::TextColored(red, "%s", st.releaseError.c_str());
    ImGui::BeginDisabled(st.verifying);
    if (ImGui::Button(st.status == DataStatus::Ok ? TR("Reinstall from disc image...") : TR("Install from disc image..."), ImVec2(0, big)))
        RunInstall(st, isoPath, installDest);
    ImGui::SameLine();
    ImGui::BeginDisabled(st.status == DataStatus::Missing);
    if (ImGui::Button(TR("Check all game files"), ImVec2(0, big))) StartVerify(st);
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (st.verifying)
    {
        uint64_t total = st.verify.total ? st.verify.total.load() : 1;
        ImGui::ProgressBar((float)((double)st.verify.done / total), ImVec2(ImGui::GetFontSize() * 14, 0), TR("Checking..."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) st.verify.cancel = true;
    }
    else if (!st.verifyResult.empty())
        ImGui::TextWrapped("%s", st.verifyResult.c_str());
    ImGui::TextDisabled("%s", TR("Select your disc image (ISO, RVZ, WIA, WBFS) in any folder, for example Download. You do not "
                                 "need the image after the installation."));

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Game code"));
    if (!dataOk) ImGui::TextDisabled("%s", TR("Install the game data first."));
    else if (st.moduleOk) ImGui::TextColored(green, "%s", TR("Game code installed"));
    else ImGui::TextColored(red, "%s", TR("Game code not installed"));
    if (!st.moduleNote.empty()) ImGui::TextWrapped("%s", st.moduleNote.c_str());
    ImGui::BeginDisabled(!dataOk || st.verifying);
    if (ImGui::Button(TR("Import game code..."), ImVec2(0, big))) ImportModule(st);
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", TR("This device cannot build the game code. The PC version of MyRecomp - Agents builds it from "
                                 "your disc data: in its launcher, open Android and choose Build game code for Android. Put "
                                 "the .mrmodule file on this device, for example in Download, then select it with the Import "
                                 "game code... button. Use the same version of the program on the PC and on this device."));

    // a bug report leaves the device through Android's save dialog (no USB or adb needed)
    ImGui::Spacing();
    ImGui::SeparatorText(TR("Help"));
    ImGui::TextDisabled("%s", TR("The bug report holds the game's logs and details about this device. Save it, then send the "
                                 "file."));
    ImGui::BeginDisabled(BugReport_Busy());
    if (ImGui::Button(TR("Make a bug report"))) BugReport_Start(false);
    ImGui::EndDisabled();
    SettingsUI_BugReportCopy(true);

    ImGui::Spacing();
    ImGui::SeparatorText(TR("This device"));
    SettingsUI_DrawDeviceSummary();

    // Host_DropFolder: on Android 13 and later only a PC over USB opens it, not the file managers
    // of the device, so the file pickers are the main way in
    ImGui::Spacing();
    ImGui::SeparatorText(TR("Exchange folder"));
    ImGui::TextWrapped("%s", Host_DropFolder().string().c_str());
    ImGui::TextDisabled("%s", TR("Install from disc image... and Import game code... take files from any folder, for example "
                                 "Download. You do not need a PC or a USB cable."));
    ImGui::TextDisabled("%s", TR("The game writes its logs and bug reports to this folder. It also finds disc images and game "
                                 "code files here. Most file managers on this device cannot open it, but a PC with a USB "
                                 "cable can."));

    ImGui::Spacing();
    ImGui::SeparatorText(TR("Controls"));
    ImGui::TextWrapped("%s", TR("Gamepad: left stick walks, right stick moves the pointer, A interacts, B runs (hold) or "
                       "cancels, LB jumps, RB centers the camera, X map, Y tasks, Back pause, Start casebook, "
                       "RT shakes the Wii Remote, D-pad gadgets and camera."));
    ImGui::PopTextWrapPos();
}
#endif
}   // namespace

// Returns true to start the game, with dataDir set to the installed data.
bool Launcher_Run(std::string& dataDir, const std::string& isoPath, const fs::path& installDestIn)
{
    fs::path installDest = installDestIn;   // follows the first-run portable choice
#ifdef _WIN32
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);   // the disc image file dialog
#endif
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_WII, "0");   // wiimote_real.cpp controls Wii Remotes, not the gamepad code of SDL
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD))
    {
        LOG_WARN("launcher: SDL video unavailable ({}), starting the game directly", SDL_GetError());
        return true;
    }
#ifdef __ANDROID__
    // The one surface of the app, full screen. Landscape like the game, unless something else set
    // the orientations (a hint of default priority does not replace one).
    SDL_SetHintWithPriority(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight", SDL_HINT_DEFAULT);
    SDL_Window* window = s_window = SDL_CreateWindow("MyRecomp - Agents", 900, 640, SDL_WINDOW_FULLSCREEN | SDL_WINDOW_RESIZABLE);
#else
    SDL_Window* window = s_window = SDL_CreateWindow("MyRecomp - Agents", 900, 640, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIDDEN);
#endif
#ifdef _WIN32
    void* native = window ? SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
#else
    void* native = window;   // DXVK's native build presents to SDL windows
#endif
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = (HWND)native;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
#ifdef __ANDROID__
    if (native)
    {
        // The device first, then the swap chain (main.cpp loaded the Vulkan driver of DXVK). If the
        // app went to the background during the start, the window has no surface yet, and the
        // first frame in the foreground makes the swap chain (ReadyToPresent).
        s_swapDesc = sd;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &s_dev, nullptr, &s_ctx)) ||
            (!NewSwapChain(WindowSurface()) && WindowSurface()))
        {
            // the game could not start either (and DXVK does not survive a second attempt)
            SDL_DestroyWindow(window);
            FATAL("{}", Video_DeviceHelp());
        }
    }
#else
    if (native && FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                                                       &sd, &s_swap, &s_dev, nullptr, &s_ctx)))
    {
        // the game could not start either (and DXVK does not survive a second attempt)
        SDL_DestroyWindow(window);
        FATAL("{}", Video_DeviceHelp());
    }
#endif
    if (!native)
    {
        LOG_WARN("launcher: no window or D3D11 device, starting the game directly");
        if (window) SDL_DestroyWindow(window);
        SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
        return true;
    }
#ifndef __ANDROID__
    CreateRTV();   // Android: NewSwapChain made it
#endif
    SDL_ShowWindow(window);

    IMGUI_CHECKVERSION();
    ImGuiContext* imgui = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    SettingsUI_LoadFont();
    SettingsUI_ApplyStyle();   // Android: StartFrame sets the sizes for fingers each frame
#ifdef __ANDROID__
    LOG_INFO("launcher: display scale {:.2f}, {:.1f} pixels per mm", SDL_GetWindowDisplayScale(window), SettingsUI_PixelsPerMm(window, 0.0f));
#endif
    ImGui_ImplSDL3_InitForD3D(window);
    ImGui_ImplDX11_Init(s_dev, s_ctx);
#ifndef __ANDROID__
    // Android: no text input at the start, because it shows the on-screen keyboard. The ImGui
    // backend starts text input when a text field needs it.
    SDL_StartTextInput(window);
#endif

    State st;
    st.data = dataDir.empty() ? installDest : fs::path(dataDir);
    Check(st);
    // test aid: BKR_UI_SHOT=<file.bmp> saves the launcher (BKR_UI_SHOT_TAB=settings: the
    // settings tab) and quits, without asking for a disc image
    const char* shot = getenv("BKR_UI_SHOT");
    const char* shotTab = getenv("BKR_UI_SHOT_TAB");
    // the first run without a disc image named shows its setup page (the portable choice and an
    // Install button) instead of opening the file dialog at once
    st.promptInstall = st.status != DataStatus::Ok && !shot && !(st.status == DataStatus::Missing && Paths_FirstRun() && isoPath.empty());
#ifdef __ANDROID__
    // Android: the page first, unless the data is damaged or a disc image is in the drop folder
    st.promptInstall = st.status != DataStatus::Ok && !shot &&
                       (st.status == DataStatus::Corrupt || !isoPath.empty() || !Install_FindImage(Host_DropFolder()).empty());
#endif

    bool play = false;
    s_quit = false;
    int frames = 0;
    while (!s_quit && !play)
    {
        SDL_Event e;
        bool any = false;
        while (SDL_PollEvent(&e))
        {
            any = true;
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) s_quit = true;
            else if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) s_resize = true;
#ifdef __ANDROID__
            // back from a different app (for example a file manager): a game code file can be in
            // the drop folder now
            else if (e.type == SDL_EVENT_DID_ENTER_FOREGROUND && st.status == DataStatus::Ok && !st.moduleOk && !st.verifying)
                Check(st);
#endif
        }
        if (s_quit) break;
        if (!any && (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) && !shot)
        {
            SDL_WaitEventTimeout(nullptr, 50);
            continue;
        }
        if (s_resize)
        {
            s_resize = false;
            ResizeSwapChain();
        }
        // first start, deleted or damaged data: ask for the disc image once the window is up
        if (st.promptInstall && frames++ > 2)
        {
            st.promptInstall = false;
            RunInstall(st, isoPath, installDest);
        }
        // first start, after installing or after an update: build the game code for this PC
        if (st.buildPending && frames++ > 2 && !shot)
        {
            st.buildPending = false;
            BuildModule(st);
        }

        ImVec2 shotSize(0, 0);
        if (shot && s_swap)
        {
            // screenshots run minimized (no client area): lay out for the back buffer
            DXGI_SWAP_CHAIN_DESC d;
            s_swap->GetDesc(&d);
            shotSize = ImVec2((float)d.BufferDesc.Width, (float)d.BufferDesc.Height);
        }
        const Page page = StartFrame(shotSize);
        ImGui::SetNextWindowPos(page.pos);
        ImGui::SetNextWindowSize(page.size);
        ImGui::Begin("launcher", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
        ImGui::TextColored(ImGui::GetStyleColorVec4(ImGuiCol_CheckMark), "MySims Agents");
        ImGui::PopFont();
#ifdef __ANDROID__
        ImGui::TextDisabled("%s", TR("Recompiled for Android"));
#else
        ImGui::TextDisabled("%s", TR("Recompiled for PC"));
#endif
        float bottom = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("tabs", ImVec2(0, -bottom));
        if (ImGui::BeginTabBar("launcherTabs"))
        {
            if (ImGui::BeginTabItem(TR("Play###play")))
            {
#ifdef __ANDROID__
                DrawHomeAndroid(st, play, isoPath, installDest);
#else
                DrawHome(st, play, isoPath, installDest);
#endif
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem(TR("Settings###settings"), nullptr,
                                    frames < 2 && shotTab && !strcmp(shotTab, "settings") ? ImGuiTabItemFlags_SetSelected : 0))
            {
                SettingsUI_Draw(SettingsHost::Launcher);
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
        if (ImGui::Button(TR("Quit"))) s_quit = true;
        SettingsUI_DrawVersion();
        ImGui::End();
#ifdef __ANDROID__
        SettingsUI_TouchScroll();   // a finger scrolls the page (the settings call it too; once a frame counts)
#endif

        ImGui::Render();
        const bool saveShot = shot && ++frames > 5 && Update_Get().state != UpdateState::Checking;   // with the update check's answer
        // Android: nothing shown (no surface, or a failed present) means no wait for the screen
        if (!PresentFrame(saveShot ? shot : nullptr)) std::this_thread::sleep_for(std::chrono::milliseconds(16));
        if (saveShot) s_quit = true;
    }

    st.verify.cancel = true;
    if (st.verifyThread.joinable()) st.verifyThread.join();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext(imgui);
#ifdef __ANDROID__
    // Android has one surface: the swap chain must be gone before the game creates its own.
    // Bound views keep the back buffer (and with it the swap chain) alive, so unbind them first.
    s_ctx->ClearState();
    s_ctx->Flush();
#endif
    if (s_rtv) s_rtv->Release();
    if (s_swap) s_swap->Release();   // Android: none while the window has no surface
    s_ctx->Release();
    s_dev->Release();
    s_rtv = nullptr;
    s_swap = nullptr;
    SDL_DestroyWindow(window);
    // the game window starts SDL video again on its own thread
    SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD);
#ifdef _WIN32
    if (SUCCEEDED(co)) CoUninitialize();
#endif
    if (play) dataDir = st.data.string();
    LOG_INFO("launcher: {}", play ? "play" : "quit");
    return play;
}
