#include "i18n.h"
#include "../update_check.h"
#include "overlay.h"
#include "notice.h"
#include "settings_ui.h"
#include "ui_shot.h"
#include "../log.h"
#include "../input/input.h"
#include "../input/wiimote_real.h"
#include "../config.h"
#ifdef __ANDROID__
#include "../input/touch_controls.h"
#endif

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_sdl3.h>

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

void App_Restart();
void Input_StopRumble();
extern uint32_t g_framesPresented;   // renderer.cpp: game frames (XFB copies) drawn

namespace
{
SDL_Window* s_window = nullptr;
ID3D11Device* s_dev = nullptr;
ID3D11DeviceContext* s_ctx = nullptr;
bool s_ready = false;
std::atomic<bool> s_open{ false };
std::atomic<bool> s_askQuit{ false };   // the HOME button's "Quit the game?" prompt
std::atomic<bool> s_everOpened{ false };   // the settings were opened this session (start hint off)
uint64_t s_hintUntil = 0;                  // "Press F1" hint: shown until then (set at the first game frame)
constexpr uint64_t HINT_MS = 10000;
bool s_askQuitFocus = false;
std::mutex s_msgMutex;
std::vector<SDL_Event> s_msgs;     // input events, replayed on the render thread
std::deque<std::string> s_texts;   // text of the queued text-input events (SDL owns the original)
// test aid: BKR_UI_SHOT_OVERLAY=<file.bmp> opens the overlay BKR_UI_SHOT_AFTER seconds
// (default 30) into the game, saves a screenshot a second later and closes it again
const char* s_shotPath = nullptr;
uint64_t s_shotOpenAt = 0;
// test aid: BKR_UI_SHOT_QUIT=<file.bmp> does the same for the quit prompt
const char* s_quitShotPath = nullptr;
uint64_t s_quitShotAt = 0;
// Overlay_Notice: one message at a time, the newest wins
std::mutex s_noticeMutex;
std::string s_noticeTitle, s_noticeDetail;
uint64_t s_noticeUntil = 0;
constexpr uint64_t NOTICE_MS = 8000;

#ifdef __ANDROID__
// Android: text input shows the on-screen keyboard and reaches Java, so ImGui does not start it
// on the render thread. ImGui reports here what its text fields want, and the window thread
// starts and stops text input (input/text_entry.cpp, Overlay_WantsTextInput).
std::mutex s_imeMutex;
bool s_imeWant = false;
SDL_Rect s_imeArea{};        // the active field, in window coordinates
float s_targetW = 0.0f;      // width of the target that the overlay draws on (pixels)

void OnImeData(ImGuiContext*, ImGuiViewport*, ImGuiPlatformImeData* d)
{
    float k = 1.0f;
    int ww = 0, wh = 0;
    if (s_window && s_targetW > 0.0f && SDL_GetWindowSize(s_window, &ww, &wh) && ww > 0) k = ww / s_targetW;
    std::lock_guard lk(s_imeMutex);
    s_imeWant = d->WantVisible || d->WantTextInput;
    s_imeArea = { (int)(d->InputPos.x * k), (int)(d->InputPos.y * k), 1, std::max(1, (int)(d->InputLineHeight * k)) };
}
#endif

[[noreturn]] void QuitGame(const char* why)
{
    LOG_INFO("quit {}", why);
    Input_StopRumble();
    fflush(nullptr);
    _Exit(0);
}

bool IsInput(const SDL_Event& e)
{
    switch (e.type)
    {
    case SDL_EVENT_KEY_DOWN: case SDL_EVENT_KEY_UP: case SDL_EVENT_TEXT_INPUT: case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_DOWN: case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_MOUSE_WHEEL:
    case SDL_EVENT_WINDOW_FOCUS_GAINED: case SDL_EVENT_WINDOW_FOCUS_LOST: case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        return true;
    default:
        return false;
    }
}

// Frame-rate counter (F1 > Video > Frame-rate counter): the game's frames per second,
// averaged over half a second, in the chosen corner at the chosen size. inset: the distance
// from the left, top and right edges (Android: the safe area and the touch controls).
void DrawFpsCounter(const ImGuiViewport* vp, float scale, const ImVec4& inset)
{
    static uint64_t lastMs = 0;
    static uint32_t lastFrames = 0;
    static float fps = 0.0f;
    const uint64_t now = SDL_GetTicks();
    const uint32_t frames = g_framesPresented;
    if (!lastMs || now < lastMs)
        lastMs = now, lastFrames = frames;
    else if (now - lastMs >= 500)
    {
        fps = (frames - lastFrames) * 1000.0f / float(now - lastMs);
        lastMs = now;
        lastFrames = frames;
    }
    const float size = std::clamp(g_config.fpsSize, 50, 300) / 100.0f;
    const float margin = 8.0f * scale;
    const bool right = g_config.fpsCorner == 1;
    ImGui::SetNextWindowPos(ImVec2(right ? vp->Pos.x + vp->Size.x - inset.z - margin : vp->Pos.x + inset.x + margin,
                                   vp->Pos.y + inset.y + margin),
                            ImGuiCond_Always, ImVec2(right ? 1.0f : 0.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.45f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * size, 4.0f * size));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 4.0f * size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
    if (ImGui::Begin("##fps", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
    {
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * size);
        ImGui::Text(TR("%.0f fps"), fps);
        ImGui::PopFont();
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
}

// A real Wii Remote drives the overlay like a gamepad (ImGui's gamepad navigation): the
// D-pad moves, A presses, B goes back; B closes the quit prompt (HOME again closes it too,
// handled with the other HOME presses in input.cpp). Without it a player with only a remote
// could not answer the prompt its HOME button opens.
struct RemoteNavState
{
    bool connected;   // ImGui navigates by gamepad only when told one is there
    bool used;        // a button was pressed while the overlay is open: show the nav cursor
};
RemoteNavState RemoteNav()
{
    static uint16_t prev = 0;   // the remote's buttons last frame, kept while the overlay is shut
    static uint16_t sent = 0;   // buttons ImGui has been told are down
    static const struct { uint16_t bit; ImGuiKey key; } kMap[] = {
        { 0x0008, ImGuiKey_GamepadDpadUp }, { 0x0004, ImGuiKey_GamepadDpadDown }, { 0x0001, ImGuiKey_GamepadDpadLeft },
        { 0x0002, ImGuiKey_GamepadDpadRight }, { 0x0800, ImGuiKey_GamepadFaceDown }, { 0x0400, ImGuiKey_GamepadFaceRight },
    };
    RealRemoteState r;
    bool connected = g_config.realRemote && RealRemote_Get(r);
    uint16_t now = connected ? r.buttons : 0;
    uint16_t pressed = now & ~prev;
    prev = now;
    bool open = s_open || s_askQuit;
    if (s_askQuit && (pressed & 0x0400))
    {
        LOG_INFO("quit prompt: keep playing (Wii Remote B)");
        s_askQuit = false;
    }
    uint16_t want = open ? now : 0;   // let go of everything when the overlay shuts
    ImGuiIO& io = ImGui::GetIO();
    for (auto& m : kMap)
        if ((want ^ sent) & m.bit) io.AddKeyEvent(m.key, (want & m.bit) != 0);
    sent = want;
    return { connected, open && pressed != 0 };
}

}   // namespace

void Overlay_Init(SDL_Window* window, ID3D11Device* device, ID3D11DeviceContext* ctx)
{
    s_shotPath = getenv("BKR_UI_SHOT_OVERLAY");
    s_quitShotPath = getenv("BKR_UI_SHOT_QUIT");
    // scripted runs drive the game: no overlay, unless a screenshot or the counter needs it
    if (Input_ScriptActive() && !s_shotPath && !s_quitShotPath && !g_config.showFps) return;
    const char* after = getenv("BKR_UI_SHOT_AFTER");
    uint64_t at = SDL_GetTicks() + (after ? atoi(after) : 30) * 1000ull;
    if (s_shotPath) s_shotOpenAt = at;
    if (s_quitShotPath) s_quitShotAt = at;
    s_window = window;
    s_dev = device;
    s_ctx = ctx;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;   // nothing to remember between runs
    // the window thread shows and hides the system cursor (with the overlay)
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad | ImGuiConfigFlags_NoMouseCursorChange;
    SettingsUI_LoadFont();
    SettingsUI_ApplyStyle();
    ImGui_ImplSDL3_InitForD3D(window);
#ifdef __ANDROID__
    ImGui::GetPlatformIO().Platform_SetImeDataFn = OnImeData;   // replaces the backend's (see OnImeData)
#endif
    ImGui_ImplDX11_Init(device, ctx);
    s_ready = true;
}

#ifdef __ANDROID__
bool Overlay_WantsTextInput(SDL_Rect* area)
{
    if (!s_ready || !s_open) return false;
    std::lock_guard lk(s_imeMutex);
    if (area) *area = s_imeArea;
    return s_imeWant;
}
#endif

bool Overlay_HandleEvent(const SDL_Event& e)
{
#ifdef __ANDROID__
    if (TouchControls_HandleEvent(e)) return true;   // a finger on the on-screen controls or the free screen
#endif
    if (!s_ready || !IsInput(e)) return false;
#ifdef __ANDROID__
    // the Back button (or the Back gesture) opens and closes the settings, and closes the quit
    // prompt. It also opens the settings while the touch controls are off.
    if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_AC_BACK)
    {
        if (s_askQuit)
        {
            LOG_INFO("quit prompt: keep playing (Back)");
            s_askQuit = false;
        }
        else
            Overlay_Toggle();
        return true;
    }
#endif
    if (s_askQuit && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
        (e.key.scancode == SDL_SCANCODE_ESCAPE || e.key.scancode == SDL_SCANCODE_N))
    {
        LOG_INFO("quit prompt: keep playing");
        s_askQuit = false;
        return true;
    }
    if (s_askQuit && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_Y)
        QuitGame("from the HOME button (Y)");
    if (!s_askQuit && e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
        (e.key.scancode == SDL_SCANCODE_F1 || (e.key.scancode == SDL_SCANCODE_ESCAPE && s_open)))
    {
        Overlay_Toggle();
        return true;
    }
    if (!Overlay_IsOpen()) return false;
    std::lock_guard lk(s_msgMutex);
    s_msgs.push_back(e);
    if (e.type == SDL_EVENT_TEXT_INPUT) s_texts.emplace_back(e.text.text ? e.text.text : "");
    // the game sees no keys or clicks while open; focus changes still reach the window
    return e.type != SDL_EVENT_WINDOW_FOCUS_GAINED && e.type != SDL_EVENT_WINDOW_FOCUS_LOST;
}

void Overlay_Notice(const std::string& title, const std::string& detail)
{
    std::lock_guard lk(s_noticeMutex);
    s_noticeTitle = title;
    s_noticeDetail = detail;
    s_noticeUntil = SDL_GetTicks() + NOTICE_MS;
}

void Overlay_Toggle()
{
    if (!s_ready || s_askQuit) return;
    s_open = !s_open;
    if (s_open) s_everOpened = true;
    LOG_INFO("settings overlay {}", s_open ? "opened" : "closed");
#ifndef __ANDROID__
    // text input (the texture pack folder field) only while the overlay is up. Android: only
    // while a text field wants it (Overlay_WantsTextInput), because it shows the on-screen keyboard.
    if (s_window) s_open ? SDL_StartTextInput(s_window) : SDL_StopTextInput(s_window);
#endif
}

bool Overlay_IsOpen() { return s_open || s_askQuit; }

bool Overlay_KeepPlaying()
{
    if (!s_askQuit) return false;
    LOG_INFO("quit prompt: keep playing (HOME)");
    s_askQuit = false;
    return true;
}

void Overlay_AskQuit()
{
    // without the overlay (scripted runs) there is no one to ask
    if (!s_ready) QuitGame("from the HOME button (no prompt in scripted runs)");
    if (s_open || s_askQuit) return;
    LOG_INFO("HOME pressed: asking to quit");
    s_askQuitFocus = true;
    s_askQuit = true;
}

bool Overlay_ShotPending()
{
    return (s_shotPath && s_shotOpenAt && SDL_GetTicks() >= s_shotOpenAt) ||
           (s_quitShotPath && s_quitShotAt && SDL_GetTicks() >= s_quitShotAt);
}

// Render thread: the overlay opened or closed. The window thread sends input to ImGui only while
// the overlay is open, so a button that was down when it closed (for example a finger when Back
// closes it) never gets its release. Release all buttons, so that ImGui does not see a held button
// at the next opening. Through the backend, which keeps its own record of the buttons.
static void ReleaseMouse()
{
    SDL_Event up{};
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.windowID = s_window ? SDL_GetWindowID(s_window) : 0;
    for (Uint8 b = SDL_BUTTON_LEFT; b <= SDL_BUTTON_X2; b++)
    {
        up.button.button = b;
        ImGui_ImplSDL3_ProcessEvent(&up);
    }
#ifdef __ANDROID__
    ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);   // no finger: nothing under the pointer
#endif
}

void Overlay_Render(float w, float h)
{
    if (!s_ready) return;
    static bool s_wasOpen = false;
    if (Overlay_IsOpen() != s_wasOpen)
    {
        s_wasOpen = !s_wasOpen;
        ReleaseMouse();   // before the new input of this frame
    }
    {
        std::vector<SDL_Event> msgs;
        std::deque<std::string> texts;
        {
            std::lock_guard lk(s_msgMutex);
            msgs.swap(s_msgs);
            texts.swap(s_texts);
        }
        for (auto& m : msgs)
        {
            if (m.type == SDL_EVENT_TEXT_INPUT)
            {
                m.text.text = texts.front().c_str();
                ImGui_ImplSDL3_ProcessEvent(&m);
                texts.pop_front();
                continue;
            }
            ImGui_ImplSDL3_ProcessEvent(&m);
        }
    }
    if (s_shotPath && s_shotOpenAt && SDL_GetTicks() >= s_shotOpenAt && !s_open) s_open = true;
    if (s_quitShotPath && s_quitShotAt && SDL_GetTicks() >= s_quitShotAt && !s_askQuit) Overlay_AskQuit();
    const RemoteNavState remote = RemoteNav();
#ifndef __ANDROID__   // Android: the update check does not work (no HTTP client)
    if (g_framesPresented > 0)
    {
        std::string t, d;
        if (Update_TakeNotice(t, d)) Overlay_Notice(t, d);
    }
#endif
    std::string noticeTitle, noticeDetail;
    {
        std::lock_guard lk(s_noticeMutex);
        if (s_noticeUntil && SDL_GetTicks() < s_noticeUntil) noticeTitle = s_noticeTitle, noticeDetail = s_noticeDetail;
        else s_noticeUntil = 0;
    }
    const bool fps = g_config.showFps;
    // "Press F1" hint (F1 > System > Interface): the first seconds after the game draws its first frame
    if (!s_hintUntil && g_framesPresented > 0) s_hintUntil = SDL_GetTicks() + HINT_MS;
    const bool hint = g_config.startHint && !s_everOpened && s_hintUntil && SDL_GetTicks() < s_hintUntil;
#ifdef __ANDROID__
    const bool touch = TouchControls_Visible();   // the on-screen controls are drawn every frame
#else
    const bool touch = false;
#endif
    if (!s_open && !s_askQuit && noticeTitle.empty() && !fps && !hint && !touch) return;

    ImGui_ImplDX11_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    if (remote.connected) ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_HasGamepad;   // the backend sets it for SDL gamepads only
    ImGui::GetIO().DisplaySize = ImVec2(w, h);   // the bound target (an off-screen one for screenshots)
#ifdef __ANDROID__
    // Android: sizes in millimetres of the screen (for fingers), times the menu size; the safe
    // area keeps the overlay away from a camera cut-out and rounded corners
    s_targetW = w;
    const float pxPerMm = SettingsUI_PixelsPerMm(s_window, w);
    float safe[4];
    SettingsUI_SafeArea(s_window, w, h, safe);
    const float scale = SettingsUI_TouchScale(pxPerMm);
#else
    // scale with the window: designed for 720p
    // F1 > System > Interface > Menu size: percent of that automatic size
    float scale = std::max(0.75f, ImGui::GetIO().DisplaySize.y / 720.0f) * std::clamp(g_config.menuSize, 50, 200) / 100.0f;
#endif
    ImGui::GetStyle().FontScaleMain = scale;
    ImGui::NewFrame();
    // The nav cursor must be showing before A can press the focused button (ImGui hides it
    // after mouse use). Shown while the quit prompt is up with a remote connected, so its first
    // A press works, and in F1 once a remote button is pressed.
    if (remote.connected && (s_askQuit || remote.used)) ImGui::SetNavCursorVisible(true);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImVec4 inset(0, 0, 0, 0);   // left, top, right: where the counter and the hint start
#ifdef __ANDROID__
    // behind the ImGui windows; the counter and the hint go below the top row of controls
    if (touch) TouchControls_Draw(ImGui::GetBackgroundDrawList(), w, h, pxPerMm, safe);
    inset = ImVec4(safe[0], std::max(safe[1], TouchControls_TopReserve()), w - safe[2], 0);
#endif
    if (fps) DrawFpsCounter(vp, scale, inset);
    if (hint && !s_open && !s_askQuit)
    {
        // below the counter when it shares the corner
        float y = inset.y + 8.0f * scale;
        if (fps && g_config.fpsCorner == 0)
            y += ImGui::GetStyle().FontSizeBase * scale * std::clamp(g_config.fpsSize, 50, 300) / 100.0f + 16.0f * scale;
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + inset.x + 8.0f * scale, vp->Pos.y + y));
        ImGui::SetNextWindowBgAlpha(0.6f);
        if (ImGui::Begin("##hint", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                                ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
                                                ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
#ifdef __ANDROID__
            ImGui::TextUnformatted(g_config.touchControls ? TR("Tap the gear button for settings")
                                                          : TR("Press Back (or both stick clicks) for settings"));
#else
            ImGui::TextUnformatted(TR("Press F1 (or both stick clicks) for settings"));
#endif
        ImGui::End();
    }
    if (!noticeTitle.empty())
    {
        ImGui::SetNextWindowPos(ImVec2(vp->GetCenter().x, vp->Pos.y + 24.0f * scale), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
        ImGui::SetNextWindowBgAlpha(0.92f);
        if (ImGui::Begin("##notice", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                                 ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoSavedSettings |
                                                 ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
        {
            ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.35f, 1.0f), "%s", noticeTitle.c_str());
            ImGui::TextUnformatted(noticeDetail.c_str());
        }
        ImGui::End();
    }
    if (!s_open && !s_askQuit)
    {
        ImGui::Render();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        return;
    }
    if (s_askQuit)
    {
        // HOME: the Wii HOME Menu is not reachable; the button asks to quit instead.
        // The game keeps running underneath without input, as under the settings.
        ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowFocus();
        bool keep = true;
        if (ImGui::Begin(TR("Quit###quit"), nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                              ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted(TR("Quit the game?"));
            ImGui::TextDisabled("%s", TR("Anything not saved is lost."));
            ImGui::Spacing();
            float bw = 150.0f * scale;
            if (ImGui::Button(TR("Quit"), ImVec2(bw, 0))) QuitGame("from the HOME button");
            ImGui::SameLine();
            if (s_askQuitFocus) ImGui::SetKeyboardFocusHere();
            if (ImGui::Button(TR("Keep playing"), ImVec2(bw, 0))) keep = false;
            if (s_askQuitFocus) ImGui::SetItemDefaultFocus(), s_askQuitFocus = false;
#ifndef __ANDROID__
            ImGui::TextDisabled("%s", TR("Y quits, N / Esc keeps playing (Wii Remote: B or HOME)"));
#endif
        }
        ImGui::End();
        if (!keep)
        {
            LOG_INFO("quit prompt: keep playing");
            s_askQuit = false;
        }
        ImGui::Render();
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (s_quitShotPath && s_quitShotAt && SDL_GetTicks() >= s_quitShotAt + 1000)
        {
            UI_SaveBoundTarget(s_dev, s_ctx, s_quitShotPath);
            LOG_INFO("quit prompt screenshot saved to {}", s_quitShotPath);
            s_quitShotAt = 0;
            s_askQuit = false;
        }
        return;
    }
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings;
#ifdef __ANDROID__
    // Android: the whole safe area, without a title bar (the screen is small; Close is at the bottom)
    ImGui::SetNextWindowPos(ImVec2(safe[0], safe[1]), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(safe[2] - safe[0], safe[3] - safe[1]), ImGuiCond_Always);
    flags |= ImGuiWindowFlags_NoTitleBar;
#else
    ImVec2 size(std::min(vp->Size.x * 0.9f, 760.0f * scale), std::min(vp->Size.y * 0.85f, 560.0f * scale));
    ImGui::SetNextWindowPos(vp->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
#endif
    bool open = true;
    if (ImGui::Begin(TR("Settings###settings"), &open, flags))
    {
        float bottom = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y;
        ImGui::BeginChild("panel", ImVec2(0, -bottom));
        SettingsUI_Draw(SettingsHost::InGame);
        ImGui::EndChild();
        if (ImGui::Button(TR("Close"))) open = false;
        ImGui::SameLine();
        if (ImGui::Button(TR("Quit game"))) QuitGame("from the settings overlay");
#ifndef __ANDROID__
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR("F1 / Esc / both stick clicks close"));
#endif
        SettingsUI_DrawVersion();
    }
    ImGui::End();
    if (SettingsUI_TakeCloseRequest()) open = false;
    if (!open) s_open = false;
    if (SettingsUI_TakeRestartRequest()) App_Restart();

    ImGui::Render();
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (s_shotPath && s_shotOpenAt && SDL_GetTicks() >= s_shotOpenAt + 1000)
    {
        UI_SaveBoundTarget(s_dev, s_ctx, s_shotPath);
        LOG_INFO("settings overlay screenshot saved to {}", s_shotPath);
        s_shotOpenAt = 0;
        s_open = false;
    }
}
