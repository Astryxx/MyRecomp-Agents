#include "config.h"
#include "log.h"
#include "input/bindings.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

Config g_config;
static std::string s_path;

static const char* const kLanguages[] = { "japanese", "english", "german", "french", "spanish", "italian", "dutch" };

static const char* Bool(bool b) { return b ? "true" : "false"; }

// The whole file, with comments, for the given settings (written on first run and
// whenever the launcher or the in-game settings change something).
std::string Config_Text(const Config& c)
{
    std::string s;
    s += "; MyRecomp - Agents settings (also editable in the launcher and in game: F1 or both stick clicks)\n\n";
    s += "[Video]\n";
    s += "; internal resolution: 0 = Auto (at least the window's size), or a multiplier (1 = 640x528, 3 = 1920x1584)\n";
    s += std::format("internal_scale = {}\n", c.internalScale);
    s += "; lower the internal resolution while the graphics card can't keep up, and raise it again when it can\n";
    s += std::format("auto_resolution = {}\n", Bool(c.autoResolution));
    s += "; anti-aliasing (MSAA): 1 (off), 2, 4 or 8 samples per pixel\n";
    s += std::format("msaa = {}\n", c.msaa);
    s += "; frame rate cap: 30 as on a Wii, or 60 (the game times everything with real time)\n";
    s += std::format("frame_rate = {}\n", c.frameRate);
    s += std::format("window_width = {}\nwindow_height = {}\n", c.windowWidth, c.windowHeight);
    s += "; F11 or Alt+Enter toggles fullscreen at runtime\n";
    s += std::format("fullscreen = {}\nvsync = {}\nwidescreen = {}\n", Bool(c.fullscreen), Bool(c.vsync), Bool(c.widescreen));
    s += "; PAL mode: the European release's video at 50 Hz, interlaced, as on a PAL TV (Dolphin's PAL60 off)\n";
    s += std::format("pal_50hz = {}\n", Bool(c.pal50));
    s += "; force anisotropic texture filtering: 1 (off), 2, 4, 8, 16\n";
    s += std::format("anisotropy = {}\n", c.anisotropy);
    s += "; post-processing: FXAA edge smoothing, and sharpening 0-100 (0 = off)\n";
    s += std::format("fxaa = {}\nsharpen = {}\n", Bool(c.fxaa), c.sharpen);
    s += "; process graphics on a second CPU core (like Dolphin's dual core)\n";
    s += std::format("gpu_thread = {}\n", Bool(c.gpuThread));
    s += "; graphics card on a PC with two: high_performance (the dedicated one) or power_saving\n";
    s += std::format("gpu = {}\n", c.gpuPowerSaving ? "power_saving" : "high_performance");
    s += "; compile new shaders in the background: no hitches, objects may appear a frame late\n";
    s += std::format("async_shaders = {}\n", Bool(c.asyncShaders));
    s += "; console copy filter: blends each line with its neighbours like a Wii (softer); off = sharp\n";
    s += std::format("copy_filter = {}\n", Bool(c.copyFilter));
    s += "; Dolphin-format HD texture packs: <dir>/<game ID>/**/tex1_*.png|dds. Empty dir searches\n";
    s += "; textures/ next to the exe, game/textures and Documents/Dolphin Emulator/Load/Textures\n";
    s += std::format("texture_pack = {}\ntexture_pack_dir = {}\n", Bool(c.texturePack), c.texturePackDir);
    s += "; frame-rate counter: on/off, top_left or top_right, size in percent (50-300)\n";
    s += std::format("show_fps = {}\nfps_position = {}\nfps_size = {}\n", Bool(c.showFps),
                     c.fpsCorner == 1 ? "top_right" : "top_left", c.fpsSize);
    s += "; size of the F1 menu and the overlays, percent of the automatic size (50-200)\n";
    s += std::format("menu_size = {}\n", c.menuSize);
    s += "; show \"Press F1 for settings\" for the first seconds of play\n";
    s += std::format("start_hint = {}\n\n", Bool(c.startHint));
    s += "[System]\n";
    s += "; english, german, french, spanish, italian, dutch, japanese\n";
    s += std::format("language = {}\n", kLanguages[std::clamp(c.language, 0, 6)]);
    s += "; freeze the game while its window is in the background\n";
    s += std::format("pause_on_focus_loss = {}\n", Bool(c.pauseOnFocusLoss));
    s += "; quick start: skip the EA logo and the intro movie (main menu in seconds)\n";
    s += std::format("quick_start = {}\n", Bool(c.quickStart));
    s += "; skip the launcher once the game is installed (hold Shift while starting to open it anyway)\n";
    s += std::format("skip_launcher = {}\n\n", Bool(c.skipLauncher));
    s += "[Updates]\n";
    s += "; look for a newer release on GitHub at start (one request to api.github.com; nothing else is sent)\n";
    s += std::format("check_at_startup = {}\n", Bool(c.updateCheck));
    s += "; a release you chose to skip (\"Skip this version\")\n";
    s += std::format("skip_version = {}\n\n", c.updateSkipVersion);
    s += "[Enhancements]\n";
    s += "; changes to the game itself. unlock_arcade: the arcade machine offers every minigame\n";
    s += std::format("unlock_arcade = {}\n", Bool(c.unlockArcade));
    s += "; the game's own UnlockEverything switch: every arcade minigame and every build item\n";
    s += std::format("unlock_everything = {}\n\n", Bool(c.unlockEverything));
    s += "[Audio]\n";
    s += "; master volume 0-100 (the game's own options menu has music, effects and voice volume)\n";
    s += std::format("master_volume = {}\n", c.masterVolume);
    s += "; output device by name, as F1 > Audio lists it (empty: the system default)\n";
    s += std::format("device = {}\n", c.audioDevice);
    s += "; swap the left and right channels (speakers or headphones wired the wrong way round)\n";
    s += std::format("swap_channels = {}\n\n", Bool(c.audioSwap));
    s += "[Input]\n";
    s += std::format("rumble = {}\n", Bool(c.rumble));
    s += "; hold camera_drag ([Keyboard], the middle mouse button) and move the mouse to turn the camera:\n";
    s += "; mouse_camera_speed in percent (25-300), mouse_camera_invert_y turns up and down over\n";
    s += std::format("mouse_camera_speed = {}\nmouse_camera_invert_y = {}\n", c.mouseCameraSpeed, Bool(c.mouseCameraInvertY));
    s += "\n[WiiRemote]\n";
    s += "; real_remote: use a real Wii Remote (with its Nunchuk) paired in Windows' Bluetooth settings\n";
    s += "; or connected through a Mayflash DolphinBar in mode 4. sensor_bar: above or below the screen\n";
    s += std::format("real_remote = {}\nsensor_bar = {}\n", Bool(c.realRemote), c.sensorBarAbove ? "above" : "below");
    s += "\n[DSU]\n";
    s += "; motion controllers through a DSU (cemuhook) server: DS4Windows, BetterJoy, SteamDeckGyroDSU,\n";
    s += "; phone apps. server = address:port, slot 1-4. buttons: its buttons and sticks act as a gamepad;\n";
    s += "; invert_stick_y: for apps that send the sticks upside down (DSUController on iPhone);\n";
    s += "; pointer: turning it moves the Wii Remote pointer (speed in percent); motion: its\n";
    s += "; accelerometer is the Wii Remote's (shake it to shake the remote)\n";
    s += std::format("enabled = {}\nserver = {}\nslot = {}\nbuttons = {}\ninvert_stick_y = {}\npointer = {}\npointer_speed = {}\nmotion = {}\n",
                     Bool(c.dsuEnabled), c.dsuServer, c.dsuSlot, Bool(c.dsuButtons), Bool(c.dsuInvertY), Bool(c.dsuPointer), c.dsuPointerSpeed,
                     Bool(c.dsuMotion));
    s += "\n[Gamepad]\n";
    s += "; the gamepad button for each Wii button: a b x y back guide start leftstick rightstick\n";
    s += "; leftshoulder rightshoulder dpup dpdown dpleft dpright none (by position: a is the bottom\n";
    s += "; face button). The left stick moves the Sim, the right stick the pointer; both stick\n";
    s += "; clicks together open the settings.\n";
    for (int i = 0; i < kControlCount; i++) s += std::format("{} = {}\n", kControls[i].key, Binding_Pad(i));
    s += "\n[Keyboard]\n";
    s += "; keys and mouse buttons, comma-separated: A-Z 0-9 F2-F10 F12 SPACE ENTER BACKSPACE TAB ESCAPE\n";
    s += "; LSHIFT RSHIFT LCTRL RCTRL LALT RALT UP DOWN LEFT RIGHT INSERT DELETE HOME_KEY END PAGEUP\n";
    s += "; PAGEDOWN NUMPAD0-NUMPAD9 MOUSE1 (left) MOUSE2 (right) MOUSE3 (middle) MOUSE4 MOUSE5 NONE.\n";
    s += "; WASD move the Sim (Nunchuk stick), IJKL the pointer, E shakes the Wii Remote (swings, tree\n";
    s += "; and forensics shakes), Q shakes the Nunchuk (this game reads only the remote).\n";
    s += "; home asks to quit the game (the Wii HOME Menu is not reachable); reset is the console's\n";
    s += "; Reset button (the game restarts).\n";
    for (int i = 0; i < kControlCount; i++) s += std::format("{} = {}\n", kControls[i].key, Binding_Keys(i));
    s += "\n[Paths]\n";
    s += "; leave empty to search next to the executable (game/extracted/DATA, game/*.iso)\n";
    s += std::format("data = {}\niso = {}\n", c.dataDir, c.isoPath);
    return s;
}

const std::string& Config_Path() { return s_path; }

bool Config_Save()
{
    if (s_path.empty()) return false;
    // write-then-rename so a crash never leaves a truncated file
    std::string tmp = s_path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) { LOG_WARN("config: cannot write {}", tmp); return false; }
    std::string text = Config_Text(g_config);
    bool ok = fwrite(text.data(), 1, text.size(), f) == text.size();
    ok = fclose(f) == 0 && ok;
    std::error_code ec;
    if (ok) std::filesystem::rename(tmp, s_path, ec);   // replaces config.ini in one step
    ok = ok && !ec;
    if (!ok) LOG_WARN("config: cannot save {}", s_path);
    return ok;
}

static std::string Trim(std::string s)
{
    auto ws = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && ws(s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && ws(s[i])) i++;
    return s.substr(i);
}

static std::string Lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

static bool ParseBool(const std::string& v)
{
    std::string l = Lower(v);
    return l == "1" || l == "true" || l == "yes" || l == "on";
}

static int ParseLanguage(const std::string& v)
{
    std::string l = Lower(v);
    for (int i = 0; i < 7; i++)
        if (l == kLanguages[i]) return i;
    if (!l.empty() && isdigit((unsigned char)l[0])) return std::clamp(atoi(l.c_str()), 0, 6);
    LOG_WARN("config: unknown language '{}', using english", v);
    return 1;
}

void Config_Load(const std::string& path)
{
    s_path = path;
    std::ifstream f(path);
    if (!f)
    {
        Config_Save();   // first run: write the defaults
        return;
    }
    std::string line, section;
    while (std::getline(f, line))
    {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#') continue;
        if (line[0] == '[')
        {
            section = Lower(Trim(line.substr(1, line.find(']') - 1)));
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = Lower(Trim(line.substr(0, eq)));
        std::string val = Trim(line.substr(eq + 1));
        Config& c = g_config;
        if (section == "video")
        {
            if (key == "internal_scale") c.internalScale = std::clamp(atoi(val.c_str()), 0, 8);
            else if (key == "auto_resolution") c.autoResolution = ParseBool(val);
            else if (key == "msaa") { int n = atoi(val.c_str()); c.msaa = n >= 8 ? 8 : n >= 4 ? 4 : n >= 2 ? 2 : 1; }
            else if (key == "frame_rate") c.frameRate = atoi(val.c_str()) >= 60 ? 60 : 30;
            else if (key == "window_width") c.windowWidth = std::max(320, atoi(val.c_str()));
            else if (key == "window_height") c.windowHeight = std::max(240, atoi(val.c_str()));
            else if (key == "fullscreen") c.fullscreen = ParseBool(val);
            else if (key == "vsync") c.vsync = ParseBool(val);
            else if (key == "widescreen") c.widescreen = ParseBool(val);
            else if (key == "pal_50hz") c.pal50 = ParseBool(val);
            else if (key == "texture_pack") c.texturePack = ParseBool(val);
            else if (key == "gpu_thread") c.gpuThread = ParseBool(val);
            else if (key == "gpu") c.gpuPowerSaving = Lower(val) == "power_saving";
            else if (key == "async_shaders") c.asyncShaders = ParseBool(val);
            else if (key == "copy_filter") c.copyFilter = ParseBool(val);
            else if (key == "anisotropy") c.anisotropy = std::clamp(atoi(val.c_str()), 1, 16);
            else if (key == "fxaa") c.fxaa = ParseBool(val);
            else if (key == "sharpen") c.sharpen = std::clamp(atoi(val.c_str()), 0, 100);
            else if (key == "texture_pack_dir") c.texturePackDir = val;
            else if (key == "show_fps") c.showFps = ParseBool(val);
            else if (key == "fps_position") c.fpsCorner = Lower(val) == "top_right" ? 1 : 0;
            else if (key == "fps_size") c.fpsSize = std::clamp(atoi(val.c_str()), 50, 300);
            else if (key == "menu_size") c.menuSize = std::clamp(atoi(val.c_str()), 50, 200);
            else if (key == "start_hint") c.startHint = ParseBool(val);
        }
        else if (section == "system")
        {
            if (key == "language") c.language = ParseLanguage(val);
            else if (key == "pause_on_focus_loss") c.pauseOnFocusLoss = ParseBool(val);
            else if (key == "quick_start") c.quickStart = ParseBool(val);
            else if (key == "skip_launcher") c.skipLauncher = ParseBool(val);
        }
        else if (section == "wiiremote")
        {
            if (key == "real_remote") c.realRemote = ParseBool(val);
            else if (key == "sensor_bar") c.sensorBarAbove = Lower(val) != "below";
        }
        else if (section == "dsu")
        {
            if (key == "enabled") c.dsuEnabled = ParseBool(val);
            else if (key == "server") c.dsuServer = val.empty() ? "127.0.0.1:26760" : val;
            else if (key == "slot") c.dsuSlot = std::clamp(atoi(val.c_str()), 1, 4);
            else if (key == "buttons") c.dsuButtons = ParseBool(val);
            else if (key == "invert_stick_y") c.dsuInvertY = ParseBool(val);
            else if (key == "pointer") c.dsuPointer = ParseBool(val);
            else if (key == "pointer_speed") c.dsuPointerSpeed = std::clamp(atoi(val.c_str()), 10, 400);
            else if (key == "motion") c.dsuMotion = ParseBool(val);
        }
        else if (section == "updates")
        {
            if (key == "check_at_startup") c.updateCheck = ParseBool(val);
            else if (key == "skip_version") c.updateSkipVersion = val;
        }
        else if (section == "enhancements")
        {
            if (key == "unlock_arcade") c.unlockArcade = ParseBool(val);
            else if (key == "unlock_everything") c.unlockEverything = ParseBool(val);
        }
        else if (section == "audio")
        {
            if (key == "master_volume") c.masterVolume = std::clamp(atoi(val.c_str()), 0, 100);
            else if (key == "device") c.audioDevice = val;
            else if (key == "swap_channels") c.audioSwap = ParseBool(val);
        }
        else if (section == "input")
        {
            if (key == "rumble") c.rumble = ParseBool(val);
            else if (key == "mouse_camera_speed") c.mouseCameraSpeed = std::clamp(atoi(val.c_str()), 25, 300);
            else if (key == "mouse_camera_invert_y") c.mouseCameraInvertY = ParseBool(val);
        }
        else if (section == "gamepad" || section == "keyboard")
        {
            for (int i = 0; i < kControlCount; i++)
                if (key == kControls[i].key) (section == "gamepad" ? c.padBind[i] : c.keyBind[i]) = val;
        }
        else if (section == "paths")
        {
            if (key == "data") c.dataDir = val;
            else if (key == "iso") c.isoPath = val;
        }
    }
}
