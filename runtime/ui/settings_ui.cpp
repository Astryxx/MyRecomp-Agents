#include "i18n.h"
#include "../input/dsu.h"
#include "../input/wiimote_pair.h"
#include "../input/wiimote_real.h"
#include "../update_check.h"
#include "../kernel/paths.h"
#include "settings_ui.h"
#include "../kernel/host.h"
#include "../config.h"
#include "../region.h"
#include "../gx/auto_res.h"
#include "../gx/hires.h"
#include "../gx/video.h"
#include "../version.h"
#include "../input/bindings.h"
#include "../input/input.h"
#include "../save_transfer.h"
#include "../audio/audio_out.h"
#include "../bug_report.h"
#include "../kernel/travel.h"
#include "../log.h"

#include <SDL3/SDL.h>
#include <imgui.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <mutex>
#include <format>
#include <string>
#include <vector>

extern bool g_asyncShaders;
void Renderer_ResetSamplers();

namespace
{
bool s_restartRequested = false;
bool s_closeRequested = false;
bool s_askRestart = false;          // open the "needs a restart" prompt next frame
const char* s_help = nullptr;      // description of the hovered setting

// Applies settings that can change while the game runs (called on the render thread).
void ApplyLive()
{
    g_videoConfig.vsync = g_config.vsync;
    g_videoConfig.internalScale = g_config.internalScale;   // the renderer rebuilds between frames
    g_videoConfig.msaa = g_config.msaa;
    g_asyncShaders = g_config.asyncShaders;
    Video_SetFullscreen(g_config.fullscreen);
    Video_SetWindowSize(g_config.windowWidth, g_config.windowHeight);
    Renderer_ResetSamplers();      // anisotropy
    Dsu_Apply();                   // DSU server / slot / on-off
    RealRemote_Apply();            // real Wii Remote on-off
    // rumble and pause-on-focus-loss read g_config directly
}

// A setting changed: save it, then apply it live or (in game) offer a restart.
void Changed(SettingsHost host, bool needsRestart)
{
    Config_Save();
    if (host != SettingsHost::InGame) return;
    if (needsRestart) s_askRestart = true;
    else ApplyLive();
}

// Opens a folder in the file manager, creating it first (a texture folder may not exist yet).
void OpenFolder(const std::filesystem::path& dir)
{
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::string url = "file:///" + std::string((const char*)dir.u8string().c_str());
    for (auto& ch : url) if (ch == '\\') ch = '/';
    if (!SDL_OpenURL(url.c_str())) LOG_WARN("opening {} failed: {}", url, SDL_GetError());
}

void Help(const char* text)
{
    if (ImGui::IsItemHovered() || ImGui::IsItemFocused()) s_help = text;
}

const char* RestartTag(SettingsHost host, bool needsRestart)
{
    return host == SettingsHost::InGame && needsRestart ? TR(" (restart)") : "";
}

bool Check(SettingsHost host, const char* label, bool& v, bool needsRestart, const char* help)
{
    std::string l = std::string(label) + RestartTag(host, needsRestart);
    bool changed = ImGui::Checkbox(l.c_str(), &v);
    Help(help);
    if (changed) Changed(host, needsRestart);
    return changed;
}

template <typename T>
bool Combo(SettingsHost host, const char* label, T& value, const T* values, const char* const* names, int count,
           bool needsRestart, const char* help)
{
    int cur = 0;
    for (int i = 0; i < count; i++)
        if (values[i] == value) cur = i;
    std::string l = std::string(label) + RestartTag(host, needsRestart);
    bool changed = false;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    if (ImGui::BeginCombo(l.c_str(), names[cur]))
    {
        for (int i = 0; i < count; i++)
            if (ImGui::Selectable(names[i], i == cur) && i != cur)
            {
                value = values[i];
                changed = true;
            }
        ImGui::EndCombo();
    }
    Help(help);
    return changed;   // the caller saves (Changed) once the new value is in g_config
}

void VideoTab(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Display"));
    Check(host, TR("Fullscreen"), c.fullscreen, false, TR("Fills the screen without a window border. F11 and Alt+Enter "
                                                          "change this setting during play."));
    Check(host, "VSync", c.vsync, false, TR("Synchronizes the picture with the monitor to prevent tearing. The game does not "
                                            "need it for its speed."));
    Check(host, TR("Widescreen (16:9)"), c.widescreen, true, TR("Shows a 16:9 picture, as the widescreen setting of the Wii. "
                                                                "Off: 4:3."));
    ImGui::BeginDisabled(!c.widescreen);
    Check(host, TR("Fill ultrawide screens"), c.ultrawide, false,
          TR("Shows more of the world at the sides if the window is wider than 16:9 (21:9, 32:9), instead of black bars. The "
             "HUD and menus stay 16:9 in the middle. Cutscenes keep their 16:9 picture."));
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Field of view"), &c.fovPercent, 75, 150, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("The angle of the camera. 100% is the view of the Wii. A higher value shows more of the world. Cutscenes do not "
            "change. You do not need to restart the game."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    // only the European release has a 50 Hz mode; grayed out once another release is installed
    const bool notPal = Region_Selected() && !IsPal();
    ImGui::BeginDisabled(notPal);
    Check(host, TR("PAL mode (50 Hz)"), c.pal50, true,
          TR("European disc only. On: interlaced video at 50 Hz, as on a PAL television. The 60 fps option then gives 50 "
             "fps. Off (default): progressive video at 60 Hz, as the PAL60 setting of the Wii."));
    ImGui::EndDisabled();
    if (notPal)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", TR("(European disc only)"));
    }
    static const int sizes[][2] = { { 1280, 720 }, { 1600, 900 }, { 1920, 1080 }, { 2560, 1440 }, { 3840, 2160 } };
    int sizeIdx = 0;
    const int sizeIds[] = { 0, 1, 2, 3, 4 };
    const char* sizeNames[] = { "1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160" };
    for (int i = 0; i < 5; i++)
        if (sizes[i][0] == c.windowWidth && sizes[i][1] == c.windowHeight) sizeIdx = i;
    if (Combo(host, TR("Window size"), sizeIdx, sizeIds, sizeNames, 5, false, TR("Size of the window when not fullscreen.")))
    {
        c.windowWidth = sizes[sizeIdx][0];
        c.windowHeight = sizes[sizeIdx][1];
        Changed(host, false);
    }

    ImGui::SeparatorText(TR("Rendering"));
    const int scales[] = { 0, 1, 2, 3, 4, 5, 6 };
    const char* scaleNames[] = { TR("Auto (window size)"), "1x (640 x 528)", "2x (1280 x 1056)", "3x (1920 x 1584)", "4x (2560 x 2112)", "5x (3200 x 2640)", "6x (3840 x 3168)" };
    if (Combo(host, TR("Internal resolution"), c.internalScale, scales, scaleNames, 7, false,
              TR("The resolution of the game picture. Auto uses at least the size of the window. 1x is the resolution of the "
                 "Wii.")))
        Changed(host, false);
    Check(host, TR("Lower it when the graphics card falls behind"), c.autoResolution, false,
          TR("Decreases the internal resolution while the graphics card cannot hold the frame rate, and increases it again "
             "later. A slow processor does not change the resolution."));
    if (host == SettingsHost::InGame && c.autoResolution)
        if (int from = AutoRes_LoweredFrom())
            ImGui::TextDisabled(TR("Lowered for now: %dx instead of %dx."), AutoRes_CurrentScale(), from);
    const int msaas[] = { 1, 2, 4, 8 };
    const char* msaaNames[] = { TR("Off"), "2x", "4x", "8x" };
    if (Combo(host, TR("Anti-aliasing (MSAA)"), c.msaa, msaas, msaaNames, 4, false,
              TR("Smooths the edges of 3D objects. This uses more of the graphics card. The cost increases with the internal "
                 "resolution.")))
        Changed(host, false);
    const int rates[] = { 30, 60, 120 };
    const char* rateNames[] = { TR("30 fps (as on a Wii)"), "60 fps", "120 fps" };
    if (Combo(host, TR("Frame rate"), c.frameRate, rates, rateNames, 3, true,
              TR("The Wii game runs at 30 fps. 60 and 120 fps do not change the game speed. 120 fps needs a fast processor "
                 "and a monitor with 120 Hz or more. Movies keep their own frame rate.")))
        Changed(host, true);
    const int anis[] = { 1, 2, 4, 8, 16 };
    const char* anisNames[] = { TR("Off (as the game sets it)"), "2x", "4x", "8x", "16x" };
    if (Combo(host, TR("Anisotropic filtering"), c.anisotropy, anis, anisNames, 5, false, TR("Sharper textures at grazing angles.")))
        Changed(host, false);
    Check(host, TR("Edge smoothing (FXAA)"), c.fxaa, false,
          TR("Smooths the edges that anti-aliasing does not change, for example leaves, fences and hair. The picture becomes "
             "a little softer."));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Sharpening"), &c.sharpen, 0, 100, c.sharpen ? "%d%%" : TR("Off"), ImGuiSliderFlags_AlwaysClamp);
    Help(TR("Makes textures and text sharper. The effect is strongest at low resolutions and with FXAA. This applies when "
            "you release the slider."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    Check(host, TR("Compile shaders in the background"), c.asyncShaders, false,
          TR("Compiles new shaders in the background, so the game does not stop when new effects appear. An object can then "
             "appear one frame late."));
    Check(host, TR("Console copy filter"), c.copyFilter, false,
          TR("Blends each line with the lines above and below, as the Wii does. If it is off, the picture is sharper."));
    Check(host, TR("Graphics on a second CPU core"), c.gpuThread, true, TR("Uses a separate CPU thread for graphics, as the dual core "
                                                                           "mode of Dolphin. Keep this setting on."));
    {
        const int gpus[] = { 0, 1 };
        const char* gpuNames[] = { TR("High performance"), TR("Power saving") };
        int gpu = c.gpuPowerSaving ? 1 : 0;
        if (Combo(host, TR("Graphics card"), gpu, gpus, gpuNames, 2, true,
                  TR("For a PC with two graphics cards, for example a laptop. High performance uses the dedicated card. "
                     "Power saving uses the integrated card, which is slower and uses less power.")))
        {
            c.gpuPowerSaving = gpu == 1;
            Changed(host, true);
        }
    }
    Check(host, TR("HD texture packs"), c.texturePack, true,
          TR("Uses texture packs for Dolphin. Put them in textures/<game ID> (for example R6QE69) in the data folder, or in the Load/Textures folder of Dolphin."));
    if (ImGui::Button(TR("Open texture pack folder"))) OpenFolder(HiRes_PackFolder());
    Help(TR("Opens the folder for texture packs. If the folder does not exist, the program makes it. Packs for Dolphin work "
            "without changes. Restart the game after you add a pack."));
    if (host == SettingsHost::InGame)
    {
        bool dump = g_dumpTextures;
        if (ImGui::Checkbox(TR("Dump textures"), &dump)) g_dumpTextures = dump;
        Help(TR("For texture pack authors: saves each texture one time as a PNG file with the correct name for a pack. This "
                "option is off again at the next start."));
        if (dump || std::filesystem::exists(HiRes_DumpFolder()))
        {
            ImGui::SameLine();
            if (ImGui::Button(TR("Open dump folder"))) OpenFolder(HiRes_DumpFolder());
        }
    }

    ImGui::SeparatorText(TR("Frame-rate counter"));
    Check(host, TR("Show frame rate"), c.showFps, false,
          TR("Shows the number of frames each second in a corner of the window."));
    ImGui::BeginDisabled(!c.showFps);
    const int corners[] = { 0, 1 };
    const char* cornerNames[] = { TR("Top left"), TR("Top right") };
    if (Combo(host, TR("Position"), c.fpsCorner, corners, cornerNames, 2, false, TR("Corner of the window the counter sits in.")))
        Changed(host, false);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Size"), &c.fpsSize, 50, 300, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("Size of the counter. 100% matches the text of this menu, which grows with the window."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);   // saved when the slider is released
    ImGui::EndDisabled();
}

// Keyboard binding capture: the control waiting for a key, whether it adds to the list,
// and whether every key was released since "Set" was clicked. The input thread reads
// s_keyCapture (SettingsUI_CapturingKey).
std::atomic<int> s_keyCapture{ -1 };
bool s_keyCaptureAdd = false;
bool s_keyCaptureArmed = false;

void BindingsChanged(SettingsHost host)
{
    Input_ReloadBindings();
    Changed(host, false);
}

void WiiRemoteSection(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Wii Remote"));
    bool was = c.realRemote;
    Check(host, TR("Use a real Wii Remote"), c.realRemote, false,
          TR("Uses a Wii Remote and Nunchuk over Bluetooth, or a Mayflash DolphinBar in mode 4. Press the button below to "
             "pair a Wii Remote. You need a sensor bar for the pointer (the DolphinBar is one). The keyboard, mouse and "
             "gamepads continue to work."));
    if (was != c.realRemote) RealRemote_Apply();
    ImGui::BeginDisabled(!c.realRemote);
    const int bar[] = { 1, 0 };
    const char* barNames[] = { TR("Above the screen"), TR("Below the screen") };
    int above = c.sensorBarAbove ? 1 : 0;
    if (Combo(host, TR("Sensor bar"), above, bar, barNames, 2, false,
              TR("The position of the sensor bar, as in the settings of the Wii. The game uses it to calculate the pointer.")))
        c.sensorBarAbove = above != 0;
    ImGui::EndDisabled();
    if (WiimotePair_Supported())
    {
        ImGui::BeginDisabled(WiimotePair_Busy());
        if (ImGui::Button(TR("Pair a Wii Remote")))
        {
            if (!c.realRemote)
            {
                c.realRemote = true;
                Changed(host, false);
                RealRemote_Apply();
            }
            WiimotePair_Start();
        }
        ImGui::EndDisabled();
        Help(TR("Press this button, then press the red SYNC button below the battery cover of the Wii Remote. This replaces "
                "an old pairing. Windows cannot pair a Wii Remote in its own settings, because it asks for a PIN. A "
                "DolphinBar does not need this step."));
        const std::string pair = WiimotePair_Status();
        if (!pair.empty()) ImGui::TextWrapped("%s", pair.c_str());
    }
    if (c.realRemote) ImGui::TextDisabled("%s", RealRemote_Status().c_str());
}

void DsuSection(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Motion controller (DSU)"));
    bool was = c.dsuEnabled;
    Check(host, TR("Use a DSU motion controller"), c.dsuEnabled, false,
          TR("Uses a motion controller through a DSU server, as Dolphin does: DS4Windows (PlayStation), BetterJoy (Nintendo "
             "Switch), SteamDeckGyroDSU, or a phone app. Start the server first. It can run on a different device."));
    if (was != c.dsuEnabled) Dsu_Apply();
    ImGui::BeginDisabled(!c.dsuEnabled);
    static char server[128] = {};
    static bool loaded = false;
    if (!loaded) { snprintf(server, sizeof(server), "%s", c.dsuServer.c_str()); loaded = true; }
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
    if (ImGui::InputText(TR("Server"), server, sizeof(server), ImGuiInputTextFlags_EnterReturnsTrue) || ImGui::IsItemDeactivatedAfterEdit())
    {
        c.dsuServer = server[0] ? server : "127.0.0.1:26760";
        snprintf(server, sizeof(server), "%s", c.dsuServer.c_str());
        Changed(host, false);
        Dsu_Apply();
    }
    Help(TR("The address and port of the DSU server. 127.0.0.1:26760 is this PC with the default port. For a phone, enter "
            "the address that the app shows."));
    const int slots[] = { 1, 2, 3, 4 };
    const char* slotNames[] = { "1", "2", "3", "4" };
    if (Combo(host, TR("Controller slot"), c.dsuSlot, slots, slotNames, 4, false, TR("The controller slot on the server. Most servers put the "
                                                                                     "first controller in slot 1.")))
        Dsu_Apply();
    Check(host, TR("Buttons and sticks"), c.dsuButtons, false,
          TR("The buttons and sticks operate as a gamepad (the Gamepad bindings above). Turn this off if the PC also detects "
             "the same controller as a gamepad. This can occur with DS4Windows and BetterJoy."));
    ImGui::BeginDisabled(!c.dsuButtons);
    Check(host, TR("Invert the sticks' up and down"), c.dsuInvertY, false,
          TR("For apps that send inverted sticks, for example DSUController on iPhone."));
    ImGui::EndDisabled();
    Check(host, TR("Point by turning the controller"), c.dsuPointer, false,
          TR("The gyro moves the pointer. Turn the controller left and right, and tilt it up and down. The touchpad button "
             "centers the pointer."));
    ImGui::BeginDisabled(!c.dsuPointer);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Pointer speed"), &c.dsuPointerSpeed, 25, 300, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("The pointer speed. At 100%, a turn of about 40 degrees moves the pointer across the screen."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    ImGui::EndDisabled();
    Check(host, TR("Shake with the controller"), c.dsuMotion, false,
          TR("The accelerometer of the controller replaces the accelerometer of the Wii Remote. Shake or swing the "
             "controller as you would the remote."));
    ImGui::EndDisabled();
    if (c.dsuEnabled) ImGui::TextDisabled("%s", Dsu_Status().c_str());
}

void InputTab(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Controller"));
    Check(host, TR("Rumble"), c.rumble, false, TR("Vibrate the controller where the Wii Remote would rumble."));
    ImGui::TextDisabled("%s", TR("Left stick: move the Sim. Right stick: the pointer. Both stick clicks: these settings."));
    ImGui::SeparatorText(TR("Mouse camera"));
    ImGui::TextWrapped("%s", TR("To turn the camera, hold the middle mouse button (\"Turn camera\" in Buttons below) and move the "
                          "mouse. The pointer does not move. A click without a movement centers the camera (Nunchuk C). The "
                          "camera invert option of the game also applies."));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Turn speed"), &c.mouseCameraSpeed, 25, 300, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("The camera speed. At 100%, the camera turns a quarter of a degree for each pixel of mouse movement."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    Check(host, TR("Invert up and down"), c.mouseCameraInvertY, false, TR("Moving the mouse up tilts the camera the other way."));
    WiiRemoteSection(host);
    DsuSection(host);

    if (s_keyCapture >= 0)
    {
        int held = Binding_HeldAny();
        if (Binding_Held(SDL_SCANCODE_ESCAPE)) s_keyCapture = -1;
        else if (!s_keyCaptureArmed) s_keyCaptureArmed = held == 0;
        else if (held)
        {
            std::string name = Binding_KeyName(held);
            std::string cur = Binding_Keys(s_keyCapture);
            bool none = Host_StrICmp(cur.c_str(), "NONE") == 0 || cur.empty();
            if (s_keyCaptureAdd && !none)
            {
                bool dup = false;
                for (int vk : Binding_ParseKeys(cur)) dup |= vk == held;
                if (!dup) cur += ", " + name;
            }
            else
                cur = name;
            c.keyBind[s_keyCapture] = cur;
            s_keyCapture = -1;
            BindingsChanged(host);
        }
    }

    ImGui::SeparatorText(TR("Buttons"));
    if (ImGui::BeginTable("bindings", 3, ImGuiTableFlags_SizingStretchProp))
    {
        ImGui::TableSetupColumn(TR("Wii"), ImGuiTableColumnFlags_WidthFixed, 110);
        ImGui::TableSetupColumn(TR("Gamepad"), ImGuiTableColumnFlags_WidthFixed, 190);
        ImGui::TableSetupColumn(TR("Keyboard and mouse"));
        ImGui::TableHeadersRow();
        for (int i = 0; i < kControlCount; i++)
        {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(TR(kControls[i].label));

            ImGui::TableNextColumn();
            std::string pad = Binding_Pad(i);
            int cur = kPadButtonCount - 1;
            for (int b = 0; b < kPadButtonCount; b++)
                if (Host_StrICmp(pad.c_str(), kPadButtons[b]) == 0) cur = b;
            ImGui::SetNextItemWidth(-1);
            if (i == kCameraDragControl)
            {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", TR("(mouse only)"));
            }
            else if (ImGui::BeginCombo("##pad", TR(kPadButtonLabels[cur])))
            {
                for (int b = 0; b < kPadButtonCount; b++)
                    if (ImGui::Selectable(TR(kPadButtonLabels[b]), b == cur))
                    {
                        c.padBind[i] = kPadButtons[b];
                        BindingsChanged(host);
                    }
                ImGui::EndCombo();
            }
            if (i == kCameraDragControl) Help(TR("A gamepad turns the camera with the D-pad, as the Wii Remote does."));
            else Help(TR("Gamepad button for this Wii button, by position (A is the bottom face button)."));

            ImGui::TableNextColumn();
            if (s_keyCapture == i)
                ImGui::TextColored(ImGui::GetStyle().Colors[ImGuiCol_CheckMark], "%s", TR("Press a key or mouse button (Esc cancels)"));
            else
            {
                if (ImGui::Button(TR("Set"))) { s_keyCapture = i; s_keyCaptureAdd = false; s_keyCaptureArmed = false; }
                Help(TR("Replace the keys: click, then press a key or mouse button."));
                ImGui::SameLine();
                if (ImGui::Button("+")) { s_keyCapture = i; s_keyCaptureAdd = true; s_keyCaptureArmed = false; }
                Help(TR("Add another key or mouse button."));
                ImGui::SameLine();
                if (ImGui::Button(TR("Clear"))) { c.keyBind[i] = "NONE"; BindingsChanged(host); }
                ImGui::SameLine();
                ImGui::TextUnformatted(Binding_Keys(i).c_str());
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button(TR("Restore default buttons")))
    {
        for (int i = 0; i < kControlCount; i++) c.padBind[i].clear(), c.keyBind[i].clear();
        BindingsChanged(host);
    }
    ImGui::TextDisabled("%s", TR("Keyboard: WASD the Nunchuk stick, IJKL the pointer, E shakes the Wii Remote, Q the Nunchuk."));
}

void AudioTab(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Audio"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Master volume"), &c.masterVolume, 0, 100, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("The volume of all sound. The Options menu of the game has separate volumes for music, effects and voices."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    {
        // the list is read when it opens (devices can come and go while the game runs)
        static std::vector<std::string> devices;
        static bool listOpen = false;
        bool changed = false;
        const bool connected = c.audioDevice.empty() || std::find(devices.begin(), devices.end(), c.audioDevice) != devices.end() ||
                               !listOpen;
        std::string preview = c.audioDevice.empty() ? TR("System default") : c.audioDevice;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        if (ImGui::BeginCombo(TR("Output device"), preview.c_str()))
        {
            if (!listOpen) devices = AudioOut_ListDevices(), listOpen = true;
            if (ImGui::Selectable(TR("System default"), c.audioDevice.empty()) && !c.audioDevice.empty())
                c.audioDevice.clear(), changed = true;
            for (size_t i = 0; i < devices.size(); i++)
            {
                ImGui::PushID((int)i);   // two devices can have the same name
                if (ImGui::Selectable(devices[i].c_str(), devices[i] == c.audioDevice) && devices[i] != c.audioDevice)
                    c.audioDevice = devices[i], changed = true;
                ImGui::PopID();
            }
            if (!connected) ImGui::TextDisabled(TR("%s is not connected"), c.audioDevice.c_str());
            ImGui::EndCombo();
        }
        else
            listOpen = false;
        Help(TR("The device that plays the sound. System default uses the default device of Windows and follows its changes. "
                "If you disconnect the selected device, the game uses the default device until you connect it again."));
        if (changed)
        {
            AudioOut_SetDevice(c.audioDevice);
            Changed(host, false);
        }
    }
    Check(host, TR("Swap left and right"), c.audioSwap, false,
          TR("Exchanges the left and right channels, for speakers or headphones with reversed wiring."));

    if (host == SettingsHost::InGame)
    {
        ImGui::SeparatorText(TR("Report a sound problem"));
        if (ImGui::Button(TR("Save the last 20 seconds of sound"))) AudioOut_RequestCapture();
        Help(TR("Saves the last seconds of sound to the audio_captures folder, for a report about a sound problem. Use it "
                "within some seconds of the problem. Ctrl+Shift+A does the same without this menu."));
        std::string last = AudioOut_LastCapture();
        if (!last.empty())
        {
            ImGui::TextWrapped(TR("Saved to %s"), last.c_str());
            if (ImGui::Button(TR("Open folder"))) SDL_OpenURL(("file:///" + last).c_str());
        }
    }
}

// Save data (F1 > System): import from / export to Dolphin. The folder picker answers through a
// callback on the window thread; the choice is taken up on the next frame.
std::mutex s_pickMutex;
std::string s_pickedFolder;
std::atomic<bool> s_picking{ false };
std::string s_saveMessage;
std::string s_confirmImport;   // path waiting for the "replace your saves?" answer
std::string s_confirmExport;   // Dolphin user folder waiting for its answer
std::vector<DolphinUser> s_dolphins;
bool s_dolphinsScanned = false;

void SaveDataSection(SettingsHost host)
{
    ImGui::SeparatorText(TR("Save data"));
    if (!s_dolphinsScanned) s_dolphins = SaveTransfer_FindDolphin(), s_dolphinsScanned = true;
    {
        std::lock_guard lk(s_pickMutex);
        if (!s_pickedFolder.empty()) s_confirmImport = s_pickedFolder, s_pickedFolder.clear();
    }
    ImGui::TextDisabled(TR("Your saves: %s"), SaveTransfer_OurSaveDir().c_str());
    if (ImGui::Button(TR("Open save folder")))
    {
        std::string url = "file:///" + SaveTransfer_OurSaveDir();
        for (auto& ch : url) if (ch == '\\') ch = '/';
        SDL_OpenURL(url.c_str());
    }
    Help(TR("Opens the folder that contains the save files (MSM_00.bin to MSM_02.bin for the three slots)."));
    for (size_t i = 0; i < s_dolphins.size(); i++)
    {
        const auto& d = s_dolphins[i];
        ImGui::PushID((int)i);
        ImGui::AlignTextToFramePadding();
        ImGui::Text(TR("Dolphin: %s%s"), d.dir.c_str(), d.hasSave ? "" : TR(" (no MySims Agents save)"));
        ImGui::BeginDisabled(!d.hasSave);
        if (ImGui::Button(TR("Import from Dolphin"))) s_confirmImport = d.dir;
        ImGui::EndDisabled();
        Help(TR("Replaces your saves with the Dolphin saves at the next start. The program first makes a backup of your "
                "saves in save_backups."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Export to Dolphin"))) s_confirmExport = d.dir;
        Help(TR("Copies your saves to this Dolphin folder. The program first makes a backup of the Dolphin saves in "
                "save_backups. Close Dolphin before you export."));
        ImGui::PopID();
    }
    ImGui::BeginDisabled(s_picking);
    if (ImGui::Button(TR("Import from a folder...")))
    {
        s_picking = true;
        SDL_ShowOpenFolderDialog(
            [](void*, const char* const* files, int) {
                if (files && files[0])
                {
                    std::lock_guard lk(s_pickMutex);
                    s_pickedFolder = files[0];
                }
                s_picking = false;
            },
            nullptr, SDL_GetKeyboardFocus(), nullptr, false);
    }
    ImGui::EndDisabled();
    Help(TR("Select a Dolphin user folder, a Wii NAND backup (the folder that contains title/), or the folder that contains "
            "MSM_00.bin. The saves must be for the installed disc (USA R6QE, Europe R5XP or Japan R5XJ)."));
    if (!s_saveMessage.empty()) ImGui::TextWrapped("%s", s_saveMessage.c_str());

    if (!s_confirmImport.empty()) ImGui::OpenPopup(TR("Import saves"));
    if (!s_confirmExport.empty()) ImGui::OpenPopup(TR("Export saves"));
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(TR("Import saves"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted(TR("Replace your saves with the ones in:"));
        ImGui::TextDisabled("%s", s_confirmImport.c_str());
        ImGui::TextUnformatted(host == SettingsHost::InGame ? TR("The program first makes a backup of your current saves. "
                                                                 "Then the game restarts.")
                                                            : TR("The program makes a backup of your current saves when the "
                                                                 "game starts."));
        if (ImGui::Button(TR("Import")))
        {
            if (SaveTransfer_StageImport(s_confirmImport, s_saveMessage) && host == SettingsHost::InGame) s_restartRequested = true;
            s_confirmImport.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) s_confirmImport.clear(), ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(TR("Export saves"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::TextUnformatted(TR("Copy your saves to the Dolphin folder?"));
        ImGui::TextDisabled("%s", s_confirmExport.c_str());
        ImGui::TextUnformatted(TR("The program first makes a backup of the Dolphin saves for this game. Close Dolphin before "
                                  "you export."));
        if (ImGui::Button(TR("Export")))
        {
            SaveTransfer_Export(s_confirmExport, s_saveMessage);
            s_dolphinsScanned = false;
            s_confirmExport.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel"))) s_confirmExport.clear(), ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// Download and install (update_install.cpp), for an available release. banner: the launcher's
// notice, which has no help line, so the help texts become tooltips there.
void UpdateInstallControls(SettingsHost host, bool banner)
{
    auto tip = [&](const char* text) {
        if (!banner) Help(text);
        else if (ImGui::BeginItemTooltip())
        {
            ImGui::PushTextWrapPos(ImGui::GetFontSize() * 28);
            ImGui::TextUnformatted(text);
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    };
    const ImVec4 orange(1.0f, 0.62f, 0.35f, 1.0f), red(1.0f, 0.45f, 0.4f, 1.0f), green(0.45f, 0.85f, 0.6f, 1.0f);
    InstallInfo in = Update_InstallGet();
    switch (in.state)
    {
    case InstallState::Idle:
    case InstallState::Failed:
        if (in.state == InstallState::Failed) ImGui::TextColored(red, "%s", in.message.c_str());
        else if (!in.message.empty()) ImGui::TextDisabled("%s", in.message.c_str());
        if (Update_Get().state != UpdateState::Available) break;
        if (ImGui::Button(TR("Download and install"))) Update_Download();
        tip(TR("Downloads the new version from GitHub and checks it. The program installs it at the next start. Your "
               "settings, saves and installed game do not change. The launcher then builds the game again for the new "
               "version."));
        ImGui::SameLine();
        if (ImGui::Button(TR("Open the download page"))) Update_OpenPage();
        tip(TR("Opens the release on GitHub in your web browser. You can read the changes there. To update without the "
               "updater, download the zip file and extract it over this folder."));
        break;
    case InstallState::Downloading:
    {
        ImGui::TextUnformatted(in.message.c_str());
        float f = in.total ? (float)((double)in.done / (double)in.total) : 0.0f;
        std::string over = in.total ? std::format("{:.1f} of {:.1f} MB", in.done / 1048576.0, in.total / 1048576.0)
                                    : std::format("{:.1f} MB", in.done / 1048576.0);
        ImGui::ProgressBar(f, ImVec2(ImGui::GetFontSize() * 18, 0), over.c_str());
        ImGui::SameLine();
        if (ImGui::Button(TR("Cancel##update"))) Update_CancelDownload();
        break;
    }
    case InstallState::Verifying:
    case InstallState::Extracting:
        ImGui::TextUnformatted(in.message.c_str());
        break;
    case InstallState::Ready:
        ImGui::TextColored(green, "%s", in.message.c_str());
        if (ImGui::Button(TR("Restart and install")))
        {
            if (host == SettingsHost::InGame) ImGui::OpenPopup(TR("Install the update?"));
            else
            {
                std::string err;
                Update_RestartToInstall(err);   // returns only on failure; the state then says why
            }
        }
        tip(TR("Closes the game, installs the new version and starts it again."));
        if (ImGui::BeginPopupModal(TR("Install the update?"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        {
            ImGui::TextUnformatted(TR("The game closes and starts again with the new version."));
            ImGui::TextColored(orange, "%s", TR("Progress since your last save is lost."));
            if (ImGui::Button(TR("Restart now")))
            {
                std::string err;
                Update_RestartToInstall(err);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(TR("Not now"))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        break;
    }
}

void UpdatesSection(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Updates"));
    Check(host, TR("Check for updates at start"), c.updateCheck, false,
          TR("Looks for a new release on GitHub when the game starts. The program sends one request to api.github.com, "
             "without data about you or your PC. It downloads and installs an update only when you tell it to."));
    UpdateInfo u = Update_Get();
    ImGui::BeginDisabled(u.state == UpdateState::Checking);
    if (ImGui::Button(TR("Check now"))) Update_CheckNow();
    ImGui::EndDisabled();
    Help(TR("Asks GitHub for the latest release now."));
    if (u.state != UpdateState::Idle)
    {
        ImGui::SameLine();
        if (u.state == UpdateState::Available)
            ImGui::TextColored(ImVec4(1.0f, 0.62f, 0.35f, 1.0f), "%s", u.message.c_str());
        else
            ImGui::TextDisabled("%s", u.message.c_str());
    }
    UpdateInstallControls(host, false);
    if (u.state == UpdateState::Available && Update_InstallGet().state == InstallState::Idle)
    {
        bool skipped = c.updateSkipVersion == u.latest;
        ImGui::BeginDisabled(skipped);
        if (ImGui::Button(skipped ? TR("Skipped") : TR("Skip this version"))) Update_SkipThisVersion();
        ImGui::EndDisabled();
        Help(TR("Hides the notice for this release. The program shows newer releases."));
    }
    ImGui::TextDisabled(TR("Version %s, from github.com/%s"), g_version, Update_RepoName());
}

// Enhancements > Travel, in game: one button per place (kernel/travel.cpp)
void TravelControls()
{
    TravelState t = Travel_GetState();
    ImGui::Indent();
    if (!t.reported)
        ImGui::TextDisabled("%s", TR("Asking the game..."));
    else if (!t.storyDone)
        ImGui::TextDisabled("%s", TR("Finish the story first: these places open after the ending."));
    else
    {
        ImGui::BeginDisabled(!t.canTravel);
        for (int i = 0; i < kTravelPlaceCount; i++)
        {
            if (i) ImGui::SameLine();
            bool here = t.here == kTravelPlaces[i].refspec;
            ImGui::BeginDisabled(here);
            if (ImGui::Button((std::string(TR(kTravelPlaces[i].name)) + "##travel" + std::to_string(i)).c_str()))
            {
                Travel_Go(i);
                s_closeRequested = true;
            }
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
        if (!t.canTravel)
            ImGui::TextDisabled("%s", TR("Not right now: wait until the cutscene, menu or loading screen is over."));
    }
    ImGui::Unindent();
}

void EnhancementsTab(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("Enhancements"));
    ImGui::TextWrapped("%s", TR("These options change the game. All of them are off by default. You do not need to restart the "
                          "game."));
    ImGui::Spacing();
    Check(host, TR("Unlock all minigames at the arcade"), c.unlockArcade, false,
          TR("The arcade machine offers all lockpicking, forensics and hacking puzzles, not only the unlocked puzzles."));
    Check(host, TR("Unlock everything"), c.unlockEverything, false,
          TR("Uses the developer switch of the game to unlock all arcade minigames and all build-mode items. If you turn it "
             "off, the game shows only the items that you unlocked."));
    // the story places have no way back of their own: keep the way home while the player is at one
    bool away = false;
    if (host == SettingsHost::InGame && c.travelStoryPlaces)
    {
        TravelState t = Travel_GetState();
        for (int i = 0; t.reported && i < kTravelPlaceCount - 1; i++) away |= t.here == kTravelPlaces[i].refspec;
    }
    ImGui::BeginDisabled(away);
    Check(host, TR("Travel to the story places after the story"), c.travelStoryPlaces, false,
          TR("After the story, the Harrier on the HQ roof can take you back to Zoe's mansion, the temple and the ski lodge. "
             "In the game, this tab has buttons that take you there from all places, and back to HQ. A save that you make at "
             "one of these places loads there. This option has no effect before the end of the story."));
    ImGui::EndDisabled();
    if (away) ImGui::TextDisabled("%s", TR("Go back to HQ before you turn this off. These places have no other way back to "
                                           "HQ."));
    if (host == SettingsHost::InGame && c.travelStoryPlaces) TravelControls();
}

void SystemTab(SettingsHost host)
{
    Config& c = g_config;
    ImGui::SeparatorText(TR("System"));
    const int langs[] = { 1, 2, 3, 4, 5, 6, 0 };
    // each language in its own name (UTF-8), so it can be found whatever the menus are in
    const char* langNames[] = { "English", "Deutsch", "Fran\xC3\xA7" "ais", "Espa\xC3\xB1" "ol", "Italiano", "Nederlands",
                                "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E" };
    const bool japan = Region_Selected() && IsJapan();
    // the launcher and this menu switch at once; the game's own text at the next start
    if (Combo(host, TR("Language"), c.language, langs, langNames, 7, true,
              TR("Language of the game, the launcher and this menu. The Japanese disc is always in Japanese. The European "
                 "disc also asks for a language at each start.")))
        Changed(host, true);
    if (japan) ImGui::TextDisabled("%s", TR("The Japanese disc always uses Japanese. This setting changes the launcher and this "
                                      "menu."));
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", I18n_Disclaimer());
    ImGui::PopTextWrapPos();
    Check(host, TR("Pause when the window is in the background"), c.pauseOnFocusLoss, false,
          TR("Freeze the game while another window has focus."));

    ImGui::SeparatorText(TR("Start-up"));
    Check(host, TR("Quick start"), c.quickStart, false,
          TR("Skips the EA logo and the intro comic, and presses A on the strap and title screens. The main menu opens after "
             "some seconds. This applies from the next start."));
    Check(host, TR("Skip the launcher"), c.skipLauncher, false,
          TR("Starts the game without the launcher. The launcher opens if the game must be installed or built, or if you "
             "hold Shift at the start. This applies from the next start."));

    ImGui::SeparatorText(TR("Report a problem"));
    {
        static bool withSaves = false;
        ImGui::BeginDisabled(BugReport_Busy());
        if (ImGui::Button(TR("Make a bug report"))) BugReport_Start(withSaves);
        ImGui::EndDisabled();
        Help(TR("Makes a zip file in the bug_reports folder. It contains the logs of the last two sessions, your settings, "
                "and the processor, memory and graphics card of your PC. Send it with a short description of the problem. "
                "The logs and settings contain folder names of your PC."));
        ImGui::SameLine();
        ImGui::Checkbox(TR("Include my saves"), &withSaves);
        Help(TR("Adds the save slot you played last, for problems in a particular place of the game."));
        std::string path, status = BugReport_Status(&path);
        if (!status.empty())
        {
            ImGui::TextWrapped("%s", status.c_str());
            if (!path.empty() && ImGui::Button(TR("Open bug_reports folder"))) OpenFolder(std::filesystem::path(std::u8string(path.begin(), path.end())).parent_path());
        }
    }

    ImGui::SeparatorText(TR("Interface"));
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
    ImGui::SliderInt(TR("Menu size"), &c.menuSize, 50, 200, "%d%%", ImGuiSliderFlags_AlwaysClamp);
    Help(TR("The size of this menu and the other overlays. 100% is the automatic size for the window. This applies when you "
            "release the slider."));
    if (ImGui::IsItemDeactivatedAfterEdit()) Changed(host, false);
    Check(host, TR("Show \"Press F1\" hint at start"), c.startHint, false,
          TR("Shows at the start of the game that F1, or a click of the two sticks, opens this menu. The hint does not "
             "appear again after you open the menu."));
    UpdatesSection(host);
    SaveDataSection(host);
    ImGui::Spacing();
    ImGui::SeparatorText(TR("Data folder"));
    ImGui::TextDisabled("%s (%s)", Paths_Data().string().c_str(), Paths_Portable() ? TR("portable install") : TR("in AppData"));
    if (ImGui::Button(TR("Open data folder"))) OpenFolder(Paths_Data());
    Help(Paths_Portable()
             ? TR("The game folder contains the settings, the saves, the installed game, the screenshots and the logs "
                  "(portable installation).")
             : TR("This folder in your user folder contains the settings, the saves, the installed game, the screenshots and "
                  "the logs. The game folder contains only the program."));
    ImGui::TextDisabled(TR("Settings file: %s"), Config_Path().c_str());
}
}   // namespace

void SettingsUI_Draw(SettingsHost host)
{
    s_help = nullptr;
    float helpH = ImGui::GetTextLineHeightWithSpacing() * 3;
    if (ImGui::BeginTabBar("settings"))
    {
        struct Tab { const char* name; void (*draw)(SettingsHost); };
        // English names; shown translated, with the English name as the ID so the open tab stays open
        // when the language changes
        static const Tab tabs[] = { { "Video", VideoTab }, { "Input", InputTab }, { "Audio", AudioTab }, { "Enhancements", EnhancementsTab },
                                    { "System", SystemTab } };
        // test aid: BKR_UI_SHOT_SUBTAB=<tab name> opens that tab first (UI screenshots)
        static const char* shotTab = getenv("BKR_UI_SHOT_SUBTAB");
        static int shotFrames = 0;
        bool pick = shotTab && shotFrames++ < 2;
        for (auto& t : tabs)
            if (ImGui::BeginTabItem((std::string(TR(t.name)) + "###" + t.name).c_str(), nullptr, pick && !Host_StrICmp(shotTab, t.name) ? ImGuiTabItemFlags_SetSelected : 0))
            {
                ImGui::BeginChild("page", ImVec2(0, -helpH), ImGuiChildFlags_None);
                t.draw(host);
                static const bool shotBottom = getenv("BKR_UI_SHOT_BOTTOM") != nullptr;   // test aid
                if (shotBottom) ImGui::SetScrollY(ImGui::GetScrollMaxY());
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    ImGui::TextWrapped("%s", s_help ? s_help : "");

    if (s_askRestart)
    {
        ImGui::OpenPopup(TR("Restart needed"));
        s_askRestart = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(TR("Restart needed"), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        ImGui::Text("%s", TR("This setting needs a restart. Restart the game?"));
        ImGui::TextDisabled("%s", TR("You keep the progress of your last save. You lose the progress after it."));
        ImGui::Spacing();
        if (ImGui::Button(TR("Restart now")))
        {
            s_restartRequested = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(TR("Later"))) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

bool SettingsUI_CapturingKey() { return s_keyCapture >= 0; }

bool SettingsUI_TakeCloseRequest()
{
    bool r = s_closeRequested;
    s_closeRequested = false;
    return r;
}

bool SettingsUI_TakeRestartRequest()
{
    bool r = s_restartRequested;
    s_restartRequested = false;
    return r;
}

void SettingsUI_DrawVersion()
{
    // Right-aligned after the last item of the footer. If there is no space, it is not shown. The
    // log and the launcher also show the version.
    ImGui::SameLine();
    float pad = ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize(g_version).x;
    if (pad < 0) return;
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + pad);
    ImGui::TextDisabled("%s", g_version);
}

void SettingsUI_LoadFont()
{
#ifdef _WIN32
    const char* windir = getenv("WINDIR");
    std::string base = windir ? windir : "C:\\Windows";
    const char* candidates[] = { "\\Fonts\\segoeui.ttf" };
#else
    std::string base;
    const char* candidates[] = { "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
                                 "/usr/share/fonts/noto/NotoSans-Regular.ttf" };
#endif
    ImFontAtlas* fonts = ImGui::GetIO().Fonts;
    bool loaded = false;
    for (const char* c : candidates)
        if (FILE* f = fopen((base + c).c_str(), "rb"))
        {
            fclose(f);
            loaded = fonts->AddFontFromFileTTF((base + c).c_str(), 18.0f) != nullptr;
            break;
        }
    if (!loaded) fonts->AddFontDefault();
    // Japanese text: Noto Sans JP from the fonts folder (development build: packaging/fonts), or
    // else a Windows font. It is merged into the font above, which supplies the Latin letters.
    // ImGui creates a glyph when it draws it for the first time, so the size of the font has no
    // cost until Japanese text appears.
    const std::filesystem::path exe = Paths_Exe();
    std::vector<std::filesystem::path> jp = { exe / "fonts" / "NotoSansJP-Regular.otf",
                                              exe.parent_path() / "packaging" / "fonts" / "NotoSansJP-Regular.otf" };
#ifdef _WIN32
    for (const char* f : { "\\Fonts\\YuGothR.ttc", "\\Fonts\\meiryo.ttc", "\\Fonts\\msgothic.ttc" })
        jp.push_back(base + f);
#endif
    for (const auto& path : jp)
    {
        std::error_code ec;
        if (!std::filesystem::is_regular_file(path, ec)) continue;
        ImFontConfig cfg;
        cfg.MergeMode = true;
        const std::string u8 = (const char*)path.u8string().c_str();
        if (fonts->AddFontFromFileTTF(u8.c_str(), 18.0f, &cfg))
        {
            LOG_INFO("ui: Japanese font {}", u8);
            return;
        }
    }
    LOG_WARN("ui: no Japanese font found; Japanese text shows as boxes");
}

void SettingsUI_ApplyStyle()
{
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 6;
    s.FrameRounding = 4;
    s.GrabRounding = 4;
    s.TabRounding = 4;
    s.WindowPadding = ImVec2(14, 12);
    s.FramePadding = ImVec2(10, 6);
    s.ItemSpacing = ImVec2(10, 8);
    ImVec4* c = s.Colors;
    const ImVec4 blue(0.12f, 0.44f, 0.92f, 1.00f), blueLight(0.23f, 0.51f, 0.96f, 1.00f),
        blueDim(0.10f, 0.30f, 0.60f, 1.00f);
    c[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.067f, 0.086f, 0.94f);
    c[ImGuiCol_PopupBg] = ImVec4(0.07f, 0.08f, 0.10f, 0.98f);
    c[ImGuiCol_Border] = ImVec4(0.24f, 0.30f, 0.40f, 0.60f);
    c[ImGuiCol_FrameBg] = ImVec4(0.11f, 0.13f, 0.17f, 1.00f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.14f, 0.20f, 0.30f, 1.00f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.15f, 0.25f, 0.40f, 1.00f);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = ImVec4(0.07f, 0.08f, 0.11f, 1.00f);
    c[ImGuiCol_CheckMark] = blue;
    c[ImGuiCol_SliderGrab] = blue;
    c[ImGuiCol_SliderGrabActive] = blueLight;
    c[ImGuiCol_Button] = ImVec4(0.13f, 0.17f, 0.24f, 1.00f);
    c[ImGuiCol_ButtonHovered] = blueLight;
    c[ImGuiCol_ButtonActive] = blue;
    c[ImGuiCol_Header] = blueDim;
    c[ImGuiCol_HeaderHovered] = blueLight;
    c[ImGuiCol_HeaderActive] = blue;
    c[ImGuiCol_Tab] = ImVec4(0.09f, 0.11f, 0.15f, 1.00f);
    c[ImGuiCol_TabHovered] = blueLight;
    c[ImGuiCol_TabSelected] = blue;
    c[ImGuiCol_TabSelectedOverline] = blueLight;
    c[ImGuiCol_SeparatorHovered] = blueLight;
    c[ImGuiCol_Text] = ImVec4(0.90f, 0.93f, 0.95f, 1.00f);
    c[ImGuiCol_TextDisabled] = ImVec4(0.55f, 0.58f, 0.62f, 1.00f);
    c[ImGuiCol_NavCursor] = blue;
    c[ImGuiCol_PlotHistogram] = blue;
}

void SettingsUI_DrawUpdateInstall() { UpdateInstallControls(SettingsHost::Launcher, true); }
